/**
 * doom_port.c - see doom_port.h. The one file that builds PureDOOM.h (untouched beside it), so it can call
 * the engine's own functions and read its state; everything of the Recon's lives here and in app_doom.cpp.
 *
 * What it does instead of PureDOOM's doom_init and doom_update:
 *   start     DOOM's own start-up, step by step (D_DoomMain), without the parts the Recon has no use for:
 *             the network, the command line. While it looks through the walls' and the things' pictures it
 *             needs only how wide each one is, so it reads only their first bytes off the card (heads_only):
 *             a third of the time.
 *   play      35 tics a second by the host's clock, as many as are due, then one picture: a slow picture
 *             drops pictures, never time. Four tics behind and the rest are let go, so a stall is a pause.
 *   draw      D_Display with the Recon's 147 rows in mind (doom_port.h "The picture").
 *   sound     the recordings and the songs in the game file, on the channels and as loud as DOOM 1.9 had them
 *             with a Sound Blaster (doom_s_start and what follows it; the mixer is doom_snd.h).
 *   feel      after each tic what happened in it, for the motor and the lights: most of it out of the sounds
 *             the engine starts (heard), the rest from what changed on the player (happened).
 *   leave     the game saved the way DOOM saves it, in a file of the Recon's own (OWN_SAVE): the first line of
 *             LOAD GAME the next time. Each level is saved as it begins, too: a battery that runs flat costs one
 *             level at most.
 *
 * Every variable here and in the engine is in the game's own window of memory (doom_window.h), so none of
 * them outlives a run, and nothing outside this file's task may touch them.
 */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_port.h"

#include "doom_meet.h"

#include <math.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

/* A step back is char -25 (ticcmd_t.forwardmove); the S3's compiler has char unsigned (library.json). */
_Static_assert((char)-1 < 0, "DOOM needs -fsigned-char");

/* The engine, every function and table of it. It is another's code, left as it is. These of its functions
 * give way to doom_fast.c's of the same name. */
#pragma weak FixedDiv2
#pragma weak doom_memset
#pragma weak doom_memcpy
#pragma weak W_CheckNumForName
#pragma weak R_DrawColumn
#pragma weak R_DrawSpan
#pragma weak I_SetChannels
#pragma weak NetUpdate
#pragma weak R_DrawColumnLow
#pragma weak R_DrawSpanLow
#pragma weak R_DrawFuzzColumn
#pragma weak R_DrawTranslatedColumn
#pragma weak P_RemoveMobj
#pragma weak G_CheckSpot
#pragma weak S_StartSoundAtVolume
#pragma weak S_StopChannel
#pragma weak S_UpdateSounds
#pragma weak S_ChangeMusic
#pragma weak I_StopSong
#pragma weak I_PauseSong
#pragma weak I_ResumeSong
#pragma weak I_SetMusicVolume
#pragma GCC diagnostic ignored "-Wpointer-to-int-cast"
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#ifdef __clang__
#pragma clang diagnostic ignored "-Wincompatible-pointer-types-discards-qualifiers"
#else
#pragma GCC diagnostic ignored "-Wdiscarded-qualifiers"
#endif
#define DOOM_IMPLEMENTATION
#include "PureDOOM.h"
#include "level_glass.h"

static void doom_level_map(uint8_t *p) {
    const mobj_t *me = players[consoleplayer].mo;
    int x=me->x>>16, y=me->y>>16;
    for(int i=0;i<numlines;i++) {
        const line_t *l=lines+i;
        if ((l->flags & ML_DONTDRAW) || !(l->flags & ML_MAPPED)) continue;
        if (l->backsector && l->frontsector && !l->special &&
            l->frontsector->floorheight==l->backsector->floorheight &&
            l->frontsector->ceilingheight==l->backsector->ceilingheight) continue;
        lg_line(p,64+((l->v1->x>>16)-x)/12,32+(y-(l->v1->y>>16))/12,
                  64+((l->v2->x>>16)-x)/12,32+(y-(l->v2->y>>16))/12);
    }
    lg_player(p, (float)(uint32_t)me->angle * (6.28318531f/4294967296.0f));
}

_Static_assert(DOOM_H == DOOM_BAR_Y, "the picture ends where the Recon's bar begins");
#define PIC       (DOOM_W * DOOM_H)
#define BAR_H     SBARHEIGHT                  /* DOOM's status bar: 32 rows, 168..199 of its screen */
#define VIEW_H    (DOOM_H - BAR_H)            /* the view over it: 115 */
#define GUN_LIFT  ((168 - VIEW_H) / 2)        /* the weapon stands on the bar, as over DOOM's 168 rows */
#define OWN_SLOT  9                           /* DOOM's menus have slots 0..5 */
#define OWN_SAVE  "doomsav9.dsg"
#define OWN_SET   "recon.set"
#define WAD_NAME  "game.wad"                  /* what the engine asks port_open for */

static doom_host_t *H;
static jmp_buf *s_out;                        /* out of whatever the engine is doing: stop() */
static int s_why;

/* ---------------------------------------------------------- the engine's calls */

static void stop(int why, const char *words)
{
    s_why = why;
    if (words && words[0]) {
        size_t n = strlen(words);
        while (n && (words[n - 1] == '\n' || words[n - 1] == ' ')) --n;
        if (n > sizeof H->why - 1) n = sizeof H->why - 1;
        memcpy(H->why, words, n);
        H->why[n] = 0;
    }
    longjmp(*s_out, 1);
}

static struct { void *p; } s_mem[64];         /* every block the engine took, given back at the end */
static size_t s_big;                          /* the next one this big instead (the heap's own) */
#define SCREENS (SCREENWIDTH * SCREENHEIGHT * 4 + 8192)       /* DOOM's four, and room for a saved game at its longest */

static void *port_try(size_t want)            /* NULL: there is none */
{
    for (unsigned i = 0; i < sizeof s_mem / sizeof *s_mem; ++i)
        if (!s_mem[i].p) return s_mem[i].p = H->mem(H->ctx, want);
    return NULL;
}

static void *port_malloc(int n)
{
    size_t want = s_big ? s_big : (size_t)n;
    s_big = 0;
    void *p = port_try(want);
    if (p) return p;
    H->no_memory = true;
    stop(DOOM_FAILED, "not enough memory");
    return NULL;
}

static void port_free(void *p)
{
    if (!p) return;
    for (unsigned i = 0; i < sizeof s_mem / sizeof *s_mem; ++i)
        if (s_mem[i].p == p) {
            s_mem[i].p = NULL;
            H->mem_free(H->ctx, p);
            return;
        }
}

static void free_all(void)
{
    for (unsigned i = 0; i < sizeof s_mem / sizeof *s_mem; ++i)
        if (s_mem[i].p) {
            H->mem_free(H->ctx, s_mem[i].p);
            s_mem[i].p = NULL;
        }
}

static char s_said[96];                       /* the last line that was an error */

static void port_print(const char *t)
{
    if (strncmp(t, "Error", 5)) return;
    strncpy(s_said, t, sizeof s_said - 1);
}

/* I_Error (-1) and I_Quit (0) end here, and must not come back. */
static void port_exit(int code)
{
    if (code && strstr(s_said, "Z_Malloc: failed")) H->no_memory = true;      /* its heap is full */
    stop(code ? DOOM_FAILED : DOOM_QUIT, code ? s_said : NULL);
}

static void port_time(int *sec, int *usec)
{
    uint32_t ms = H->ms(H->ctx);
    *sec = (int)(ms / 1000) + 1;              /* (I_GetTime takes a first second of 0 as not set) */
    *usec = (int)(ms % 1000) * 1000;
}

static char *port_getenv(const char *v) { (void)v; return NULL; }

/* DOOM between Recons (doom_net.h): "a match", before the tic. What the rest of this file has to know of it. */
static bool s_match;                          /* one is on */
static doom_net_t s_net;
static int s_beat;                            /* looks at the hands: a tic's each, also where a match stands still */
static void net_work(void);
static angle_t turned(void);                  /* the turns of this player's moves that are under way */
static const char *missing(void);             /* "waiting for indigo"; NULL: the match goes on */
static void match_leave(int ch);              /* END GAME's question, answered */
static doom_meet_t s_meet;                    /* who else has a match's page up, as long as this one has */
static int s_airs;                            /* how the radio stands (DOOM_AIR_*) */
static uint32_t s_strange;                    /* a packet of another fleet's was heard then; 0 none */

/* The game file, and the saved games. */
static char s_wad;                            /* its address stands for the open game file */
static uint32_t s_at;                         /* where in it */
static bool s_starting;                       /* start(): leaving drops everything at once */
static bool s_heads;                          /* heads_only */
static uint32_t s_whole[4];                   /* where the lumps begin that are read whole all the same */
static void *s_wfile;                         /* a saved game being written */
static bool s_wok, s_written;                 /* ... all of it so far; and safe on the card */
static bool s_wown;                           /* ... the Recon's own: a checksum goes after it */
static uint32_t s_wsum;

#define SUM0 2166136261u
static uint32_t sum(uint32_t h, const void *p, int n)
{
    for (int i = 0; i < n; ++i) h = (h ^ ((const byte *)p)[i]) * 16777619u;
    return h;
}

static bool is_own(const char *name)
{
    const size_t n = strlen(name);
    return n > 4 && !strcmp(name + n - 4, ".dsg");
}

static void *port_open(const char *name, const char *mode)
{
    const bool wr = mode[0] == 'w';
    if (!strcmp(name, WAD_NAME)) {
        s_at = 0;
        return wr ? NULL : &s_wad;
    }
    if (!is_own(name)) return NULL;           /* DOOM's settings file: none, its defaults every time */
    void *f = H->open(H->ctx, name, wr);
    if (wr) {
        s_wfile = f;
        s_wok = f != NULL;
        s_written = false;
        s_wown = !strcmp(name, OWN_SAVE);
        s_wsum = SUM0;
    }
    return f;
}

static void port_close(void *f)
{
    if (!f || f == &s_wad) return;
    if (f == s_wfile && s_wown && s_wok) s_wok = H->write(H->ctx, f, &s_wsum, 4) == 4;
    const bool ok = H->close(H->ctx, f);
    if (f == s_wfile) {
        s_written = ok && s_wok;
        s_wfile = NULL;
    }
}

static bool wad_read(uint32_t off, void *to, uint32_t n)
{
    H->read_bytes += n;
    H->reads++;
    if (H->wad_read(H->ctx, off, to, n)) return true;
    H->card_failed = true;
    return false;
}

/* The first bytes of a picture: its size, and where each of its columns is, which is all R_InitData looks
 * at (R_GenerateLookup, R_InitSpriteLumps). What is not read is zero, and start() drops every one again. */
static bool heads_only(void *to, uint32_t n)
{
    byte *b = to;
    uint32_t have = 512;
    if (!wad_read(s_at, b, have)) return false;
    uint32_t need = 8 + 4 * (uint32_t)(b[0] | b[1] << 8);
    if (need > n) need = n;
    if (need > have) {
        if (!wad_read(s_at + have, b + have, need - have)) return false;
        have = need;
    }
    memset(b + have, 0, n - have);
    return true;
}

static int port_read(void *f, void *to, int n)
{
    if (f != &s_wad) return f ? H->read(H->ctx, f, to, n) : 0;
    if (n <= 0) return 0;
    if (s_starting && H->want(H->ctx) == DOOM_LEAVE) stop(DOOM_LEFT, NULL);
    if (s_at >= H->wad_size) return 0;
    uint32_t k = (uint32_t)n;
    if (k > H->wad_size - s_at) k = H->wad_size - s_at;
    bool whole = !s_heads || k <= 1024;
    for (unsigned i = 0; i < 4 && !whole; ++i) whole = s_whole[i] == s_at;
    if (!(whole ? wad_read(s_at, to, k) : heads_only(to, k))) return 0;
    s_at += k;
    if (s_net.state || s_meet.is) net_work(); /* (a level takes a second to load: the others are to hear of this one) */
    return (int)k;
}

static int port_write(void *f, const void *from, int n)
{
    if (!f || f == &s_wad) return 0;
    int k = H->write(H->ctx, f, from, n);
    if (k != n) s_wok = false;
    s_wsum = sum(s_wsum, from, n);
    return k;
}

static int port_seek(void *f, int off, doom_seek_t from)
{
    if (f == &s_wad) {
        s_at = from == DOOM_SEEK_SET ? (uint32_t)off : from == DOOM_SEEK_CUR ? s_at + (uint32_t)off : H->wad_size + (uint32_t)off;
        return 0;
    }
    if (!f) return -1;
    if (from == DOOM_SEEK_END) off += H->size(H->ctx, f);
    s_at = (uint32_t)off;                     /* (saved games are only ever seeked to their ends) */
    return H->seek(H->ctx, f, off) ? 0 : -1;
}

static int port_tell(void *f) { (void)f; return (int)s_at; }
static int port_eof(void *f) { (void)f; return 1; }

/* Which of the game file's pieces has this name, the last one that has it; -1 none. The engine looks through all of
 * their names each time, 25 KB of the board's slow memory, and it asks often: a menu with three sliders ninety times
 * a picture, a level for each of its floors. */
#define NAMES     4096                        /* (DOOM II has 2,919) */
static short s_name[512], s_same[NAMES];      /* the last one whose name comes here, the first is 1, 0 none; the one before it */
static int s_filed;

static unsigned name_at(const char *n)
{
    uint32_t a, b;
    memcpy(&a, n, 4);
    memcpy(&b, n + 4, 4);
    return (a ^ b * 0x9e3779b1u) * 0x85ebca6bu >> 23;
}

int doom_lump(const char *name)
{
    char n[8] = { 0 };
    int i;
    for (i = 0; i < 8 && name[i]; ++i) n[i] = (char)doom_toupper(name[i]);
    if (numlumps > NAMES)
        for (i = numlumps - 1; i >= 0 && memcmp(lumpinfo[i].name, n, 8);) --i;
    else {
        for (; s_filed < numlumps; ++s_filed) {
            const unsigned at = name_at(lumpinfo[s_filed].name);
            s_same[s_filed] = s_name[at];
            s_name[at] = (short)(s_filed + 1);
        }
        for (i = s_name[name_at(n)] - 1; i >= 0 && memcmp(lumpinfo[i].name, n, 8);) i = s_same[i] - 1;
    }
    /* co-op's tally asks for the French word for "items", in any language: the free game has not got it */
    return i < 0 && !memcmp(n, "WIOBJ\0\0", 8) ? doom_lump("WIOSTI") : i;
}

/* ------------------------------------------------------------------ the picture */

enum { P_NONE, P_GAME, P_WHOLE, P_STORY, P_FIT };       /* what is drawn: a level; a whole 320 x 200; the story; DOOM_H rows, s_pic */
static uint8_t s_kind;
static int s_top;                             /* the story: rows of it that are gone over the top */
static byte *s_pic;                           /* 320 x DOOM_H (64,000 bytes: the melt copies whole screens) */
static bool s_layer;                          /* something over it: screens[2] and [3] (layer) */
static bool s_melt;                           /* from one picture to the next, DOOM's melt */
static bool s_keep = true;                    /* what stands still behind a menu is not drawn again for each of its pictures
                                               * (the tests turn this off, to compare) */
static bool s_still;                          /* the picture is the title's, the same one as long as it is up, */
static uint16_t *s_page;                      /* ... kept here as it goes to the glass; NULL: there was no memory for it */
static bool s_paged, s_pageDim;               /* ... it is in there; with a menu over it */
static uint16_t s_lut[256], s_dim[256];       /* the palette in the panel's bytes, and at half its light */
static byte s_pal[256 * 3];                   /* ... made from this one, */
static byte s_lit[256 * 3], s_tone[256];      /* ... as light as H->gamma has it; a grey's way there (tone) */
static int s_gamma = -1;
static bool s_bar;                            /* the status bar needs drawing whole */
static bool s_barred;                         /* the level's picture ends with it */

static bool full_view(void) { return screenblocks >= 11; }
static int view_rows(void) { return full_view() ? DOOM_H : VIEW_H; }

static uint16_t swapped(int r, int g, int b)
{
    const uint16_t c = (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
    return (uint16_t)(c << 8 | c >> 8);
}

/* As light as H->gamma has it. 0, 1 and 2 are DOOM's (its 0, 2 and 4). 3 to 5 are for a small screen by day, where
 * DOOM's dark end is all one black: the colours are those of its 4, a little paler, on a light that goes up a softer
 * curve and starts above black. What is all colour (blood, the keys, slime) stays as light as DOOM has it: lighter
 * still it would be another colour (red went pink, the user: "it looked better before"), and black stays black. */
static const struct { float lift, bend; } k_tone[] = { { 0.10f, 0.40f }, { 0.15f, 0.35f }, { 0.20f, 0.30f } };
#define GAMMAS    (3 + (int)(sizeof k_tone / sizeof *k_tone))

static void tone(int g)
{
    const float lift = k_tone[g - 3].lift;
    for (int i = 0; i < 256; ++i) {
        const float y = i / 255.0f, up = lift * (y < 0.02f ? y / 0.02f : 1);
        s_tone[i] = (byte)(255 * (up + (1 - lift) * powf(y, k_tone[g - 3].bend)) + 0.5f);
    }
}

static int luma(const int c[3]) { return (77 * c[0] + 150 * c[1] + 29 * c[2]) >> 8; }

static void palette(void)
{
    const int g = H->gamma < GAMMAS ? H->gamma : GAMMAS - 1;
    if (g == s_gamma && !memcmp(s_pal, screen_palette, sizeof s_pal)) return;
    s_paged = false;
    if (g != s_gamma && g > 2) tone(g);
    s_gamma = g;
    memcpy(s_pal, screen_palette, sizeof s_pal);
    for (int i = 0; i < 256; ++i) {
        const int p[3] = { s_pal[3 * i], s_pal[3 * i + 1], s_pal[3 * i + 2] };
        int c[3];
        for (int j = 0; j < 3; ++j) c[j] = gammatable[g < 3 ? 2 * g : 4][p[j]];
        const int most = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : c[1] > c[2] ? c[1] : c[2];
        const int least = c[0] < c[1] ? (c[0] < c[2] ? c[0] : c[2]) : c[1] < c[2] ? c[1] : c[2];
        if (g > 2 && most) {
            const int hue = (most - least) * 255 / most, all = hue * hue / 255, y = luma(c), t = s_tone[luma(p)];  /* (all: 0 a grey, 255 all colour) */
            const int to = t + (y - t) * all / 255;
            for (int j = 0; j < 3; ++j) {
                c[j] = to + (c[j] - y) * 7 / 8;
                c[j] = c[j] < 0 ? 0 : c[j] > 255 ? 255 : c[j];
            }
        }
        for (int j = 0; j < 3; ++j) s_lit[3 * i + j] = (byte)c[j];
        s_lut[i] = swapped(c[0], c[1], c[2]);
        s_dim[i] = swapped(c[0] * 3 / 8, c[1] * 3 / 8, c[2] * 3 / 8);
    }
}

/* The view 320 wide and as high as the Recon has room for (R_ExecuteSetViewSize made it 168 or 200). */
static void fit_view(void)
{
    const int h = view_rows();
    viewheight = h;
    centery = h / 2;
    centeryfrac = centery << FRACBITS;
    R_InitBuffer(scaledviewwidth, viewheight);
    for (int i = 0; i < viewwidth; ++i) screenheightarray[i] = (short)viewheight;
    for (int i = 0; i < viewheight; ++i) {
        fixed_t dy = ((i - viewheight / 2) << FRACBITS) + FRACUNIT / 2;
        yslope[i] = FixedDiv((viewwidth << detailshift) / 2 * FRACUNIT, doom_abs(dy));
    }
}

/* Row y of the Recon's screen out of DOOM's, where it is one of DOOM's. */
static const byte *row8(int y)
{
    if (s_kind == P_FIT) return s_pic + y * DOOM_W;
    if (s_kind == P_GAME && y >= VIEW_H && s_barred) y += 168 - VIEW_H;
    else if (s_kind == P_WHOLE) y = (y * SCREENHEIGHT + SCREENHEIGHT / 2) / DOOM_H;
    else if (s_kind == P_STORY) y += s_top;
    return screens[0] + y * DOOM_W;
}

/* What is on the screen, as DOOM_H rows of DOOM's colours. */
static void to_pic(byte *to)
{
    for (int y = 0; y < DOOM_H; ++y) memcpy(to + y * DOOM_W, row8(y), DOOM_W);
}

/* Row y of a whole picture: the mean of the rows it covers (200 in 147: one and a third, so two or three),
 * each by how much of it. */
static void row_whole(int y, uint16_t *d, bool dim)
{
    const int from = y * SCREENHEIGHT;        /* in 147ths of a row; it covers 200 of them */
    const int r0 = from / DOOM_H, w0 = DOOM_H - from % DOOM_H;
    const int w1 = SCREENHEIGHT - w0 < DOOM_H ? SCREENHEIGHT - w0 : DOOM_H, w2 = SCREENHEIGHT - w0 - w1;
    const byte *a = screens[0] + r0 * DOOM_W;
    const byte *b = w1 > 0 ? a + DOOM_W : a, *c = w2 > 0 ? b + DOOM_W : b;
    for (int x = 0; x < DOOM_W; ++x) {
        const byte *p = s_lit + 3 * a[x], *q = s_lit + 3 * b[x], *r = s_lit + 3 * c[x];
        int v[3];
        for (int k = 0; k < 3; ++k) {
            v[k] = (p[k] * w0 + q[k] * w1 + r[k] * w2) * 328 >> 16;
            if (dim) v[k] = v[k] * 3 / 8;
        }
        d[x] = swapped(v[0], v[1], v[2]);
    }
}

/* fn draws something of DOOM's (a menu) to go over the picture at its own size: drawn twice, on two
 * grounds; where the two agree it drew, where they differ the picture shows. */
static void layer(void (*fn)(void))
{
    byte *const was = screens[0];
    memset(screens[2], 0, PIC);
    memset(screens[3], 255, PIC);
    screens[0] = screens[2];
    fn();
    screens[0] = screens[3];
    fn();
    screens[0] = was;
    s_layer = true;
}

static bool lighting(void);

/* Where the time goes: each step's microseconds, added up for the host. */
static uint32_t now_us(void) { return H->us ? H->us(H->ctx) : H->ms(H->ctx) * 1000u; }
static uint32_t s_since;
static void spent(int on)
{
    const uint32_t t = now_us();
    if (on >= 0) H->spent[on] += t - s_since;
    s_since = t;
}

/* The picture to the host, the rows that changed. */
static void emit(void)
{
    uint32_t rows[(DOOM_H + 31) / 32] = { 0 };
    uint16_t line[DOOM_W];
    bool any = false;
    const bool go = s_kind != P_NONE && H->turn(H->ctx);
    spent(DOOM_T_WAIT);
    if (!go) return;
    palette();
    if (H->level_map && s_kind==P_GAME && gamestate==GS_LEVEL && players[consoleplayer].mo)
        H->level_map(H->ctx,doom_level_map);
    const bool cross = crosshair && s_kind == P_GAME && !s_layer && !automapactive;
    const bool dim = s_layer && !lighting();                  /* (how light it is being set: to be seen as it will be) */
    const bool still = s_still && s_kind == P_WHOLE && s_page && s_keep;
    const bool paged = still && s_paged && s_pageDim == dim;
    for (int y = 0; y < DOOM_H; ++y) {
        if (paged) memcpy(line, s_page + y * DOOM_W, sizeof line);
        else if (s_kind == P_WHOLE) {
            row_whole(y, line, dim);
            if (still) memcpy(s_page + y * DOOM_W, line, sizeof line);
        } else {
            const byte *s = row8(y);
            const uint16_t *lut = dim ? s_dim : s_lut;
            for (int x = 0; x < DOOM_W; ++x) line[x] = lut[s[x]];
        }
        if (cross && abs(y - centery) <= 3) {
            if (y == centery) line[DOOM_W / 2 - 3] = line[DOOM_W / 2 - 2] = line[DOOM_W / 2 + 2] = line[DOOM_W / 2 + 3] = s_lut[4];
            else if (abs(y - centery) >= 2) line[DOOM_W / 2] = s_lut[4];
        }
        if (s_layer) {
            const uint32_t *a = (const uint32_t *)(screens[2] + y * DOOM_W), *b = (const uint32_t *)(screens[3] + y * DOOM_W);
            for (int i = 0; i < DOOM_W / 4; ++i) {
                if (!a[i] && !~b[i]) continue;                /* (four points with nothing on them: most are) */
                const byte *p = (const byte *)(a + i), *q = (const byte *)(b + i);
                for (int k = 0; k < 4; ++k)
                    if (p[k] == q[k]) line[4 * i + k] = s_lut[p[k]];
            }
        }
        uint16_t *o = H->out + y * DOOM_W;
        if (!memcmp(o, line, sizeof line)) continue;
        memcpy(o, line, sizeof line);
        rows[y >> 5] |= 1u << (y & 31);
        any = true;
    }
    s_paged = still;
    s_pageDim = dim;
    if (any) H->show(H->ctx, rows);
    H->frames++;
    spent(DOOM_T_ROWS);
}

/* ------------------------------------------------------------------ the words */

/* A line of DOOM's small letters, in the middle. */
static void say(int y, const char *t)
{
    const int x = (DOOM_W - M_StringWidth((char *)t)) / 2;
    M_WriteText(x < 0 ? 0 : x, y, (char *)t);
}

/* ... at twice their size, from x on. */
static void big(int x, int y, const char *t)
{
    for (; *t; ++t) {
        const int c = doom_toupper(*t) - HU_FONTSTART;
        if (c < 0 || c >= HU_FONTSIZE) { x += 8; continue; }
        const patch_t *p = hu_font[c];
        const int w = SHORT(p->width), px = x - 2 * SHORT(p->leftoffset), py = y - 2 * SHORT(p->topoffset);
        for (int i = 0; i < w; ++i)
            for (const byte *b = (const byte *)p + LONG(p->columnofs[i]); b[0] != 0xff; b += b[1] + 4)
                for (int k = 0; k < b[1]; ++k) {
                    const int tx = px + 2 * i, ty = py + 2 * (b[0] + k);
                    if (tx < 0 || tx > DOOM_W - 2 || ty < 0 || ty > DOOM_H - 2) continue;
                    byte *d = screens[0] + ty * SCREENWIDTH + tx;
                    d[0] = d[1] = d[SCREENWIDTH] = d[SCREENWIDTH + 1] = b[3 + k];
                }
        x += 2 * w;
    }
}

/* DOOM's questions ask for keys the Recon has not got: the same question, and the two answers with the button
 * that gives each, a finger's to tap. Words that ask nothing have one, for either button. */
#define ANSWER_Y  88                          /* the first one's row */
#define ANSWER_H  26
#define ANSWER_X  62
static int s_answer = -1;                     /* the one a finger is on */

static void there(int ch)                     /* the question a tap on the Recon's bar brought, answered */
{
    if (ch == 'y') stop(DOOM_THERE, NULL);
}

static const char *answer(int i)
{
    if (!messageNeedsInput) return i ? NULL : "go on";
    if (messageRoutine == there) return i == 0 ? "open it" : i == 1 ? "keep playing" : NULL;
    if (messageRoutine == M_QuitResponse) return i == 0 ? "quit" : i == 1 ? "keep playing" : NULL;
    return i == 0 ? "yes" : i == 1 ? "no" : NULL;
}

static int answer_at(int y)
{
    const int i = y < ANSWER_Y - 10 ? -1 : (y - ANSWER_Y + 8) / ANSWER_H;
    return i >= 0 && answer(i > 2 ? 2 : i) ? i : -1;
}

static void draw_question(void)
{
    char t[256], *end = NULL;
    strncpy(t, messageString, sizeof t - 1);
    t[sizeof t - 1] = 0;
    static const char *const keys[] = { PRESSYN, PRESSKEY, DOSY };
    for (unsigned i = 0; i < sizeof keys / sizeof *keys && !end; ++i) end = strstr(t, keys[i]);
    if (!end) end = t + strlen(t);
    while (end > t && (end[-1] == '\n' || end[-1] == ' ')) --end;
    *end = 0;
    for (char *from = t, *gap = NULL, *p = t; *p; ++p) {       /* a line too wide goes on in the next */
        if (*p == '\n') { from = p + 1, gap = NULL; continue; }
        if (*p != ' ') continue;
        *p = 0;
        const bool wide = M_StringWidth(from) > DOOM_W - 24;
        *p = ' ';
        if (wide && gap) *gap = '\n', from = gap + 1;
        gap = p;
    }
    int lines = 1;
    for (const char *p = t; *p; ++p) lines += *p == '\n';
    int y = (ANSWER_Y - lines * 12) / 2 + 2;
    for (char *p = t, *q; p; p = q, y += 12) {
        q = strchr(p, '\n');
        if (q) *q++ = 0;
        say(y, p);
    }
    for (int i = 0; answer(i); ++i) {
        const int ay = ANSWER_Y + i * ANSWER_H;
        if (messageNeedsInput) M_WriteText(ANSWER_X, ay + 4, i ? "usr2" : "usr1");
        big(ANSWER_X + 46, ay, answer(i));
        if (i == s_answer) V_DrawPatchDirect(ANSWER_X - 32, ay - 2, 0, W_CacheLumpName(skullName[whichSkull], PU_CACHE));
    }
}

/* ------------------------------------------------------------------ the menus' pages */

/* DOOM lays them out on 200 rows. Here each page is put together anew for the rows there are, of DOOM's own
 * pictures and letters, its lines 16 rows apart as there. */

static void centred(char *lump, int y)        /* a word of the menus', in the middle */
{
    patch_t *p = W_CacheLumpName(lump, PU_CACHE);
    V_DrawPatchDirect((DOOM_W - SHORT(p->width)) / 2, y, 0, p);
}

/* The DOOM over the main menu, 123 x 60, at two thirds of it: six lines have to go under it. Each point is the mean
 * of those it covers, in the nearest of DOOM's colours. */
#define LOGO_W    82
#define LOGO_H    40
static byte s_logo[LOGO_H][LOGO_W];           /* 255: nothing there */
static bool s_logoMade;

static void make_logo(void)
{
    const patch_t *p = W_CacheLumpName("M_DOOM", PU_CACHE);
    const byte *pal = W_CacheLumpName("PLAYPAL", PU_CACHE);
    byte *const full = screens[3];            /* (the layer's, which is drawn anew each time) */
    const int w = SHORT(p->width), h = SHORT(p->height);
    if (w * h > SCREENWIDTH * SCREENHEIGHT) return;
    memset(full, 255, (size_t)(w * h));
    for (int x = 0; x < w; ++x)
        for (const byte *b = (const byte *)p + LONG(p->columnofs[x]); b[0] != 0xff; b += b[1] + 4)
            for (int k = 0; k < b[1]; ++k)
                if (b[0] + k < h) full[(b[0] + k) * w + x] = b[3 + k];
    for (int y = 0; y < LOGO_H; ++y)
        for (int x = 0; x < LOGO_W; ++x) {
            int n = 0, c[3] = { 0 }, best = 1 << 30;
            for (int i = 0; i < 9; ++i) {     /* 3 x 3 half points of it */
                const int sx = (3 * x + i % 3) / 2, sy = (3 * y + i / 3) / 2;
                const int v = sx < w && sy < h ? full[sy * w + sx] : 255;
                if (v == 255) continue;
                ++n;
                for (int j = 0; j < 3; ++j) c[j] += pal[3 * v + j];
            }
            s_logo[y][x] = 255;
            if (n < 5) continue;
            for (int v = 0; v < 255; ++v) {
                const int r = c[0] / n - pal[3 * v], g = c[1] / n - pal[3 * v + 1], b = c[2] / n - pal[3 * v + 2];
                const int off = 3 * r * r + 4 * g * g + 2 * b * b;
                if (off < best) best = off, s_logo[y][x] = (byte)v;
            }
        }
    s_logoMade = true;
}

static void draw_logo(int y0)
{
    for (int y = 0; y < LOGO_H; ++y)
        for (int x = 0; x < LOGO_W; ++x)
            if (s_logo[y][x] != 255) screens[0][(y0 + y) * SCREENWIDTH + (DOOM_W - LOGO_W) / 2 + x] = s_logo[y][x];
}

/* A word in DOOM's menu letters that the game file has not got, out of words that it has. */
typedef struct { char *of; byte from, to; } piece_t;
static const piece_t k_cheats[] = {
    { "M_SKILL", 0, 16 }, { "M_SKILL", 17, 31 }, { "M_SKILL", 77, 90 }, { "M_DETAIL", 140, 153 }, { "M_DETAIL", 128, 139 }, { "M_SKILL", 63, 77 },
    { NULL, 0, 0 },
}, k_sensitivity[] = { { "M_SVOL", 0, 15 }, { "M_MSENS", 98, 206 }, { NULL, 0, 0 } },
k_light[] = { { "M_LOADG", 0, 15 }, { "M_GDHIGH", 14, 48 }, { "M_DETAIL", 128, 139 }, { NULL, 0, 0 } };
#define CHEATS_W  81
static const piece_t k_deathmatch[] = {
    { "M_EPI1", 206, 249 }, { "M_EPI1", 159, 185 }, { "M_HURT", 65, 80 }, { "M_DETAIL", 139, 153 }, { "M_HURT", 44, 56 }, { "M_EPISOD", 35, 62 }, { NULL, 0, 0 },
}, k_coop[] = {
    { "M_SKILL", 0, 16 }, { "M_SKILL", 31, 46 }, { "M_EPI1", 61, 69 }, { "M_SKILL", 46, 62 }, { "M_OPTION", 17, 31 }, { NULL, 0, 0 },
}, k_start[] = { { "M_EPI2", 50, 65 }, { "M_DETAIL", 128, 153 }, { "M_HURT", 30, 56 }, { NULL, 0, 0 } }, k_level[] = { { "M_SKILL", 164, 231 }, { NULL, 0, 0 } },
k_monsters[] = {
    { "M_MSENS", 0, 32 }, { "M_MSENS", 110, 139 }, { "M_MSENS", 144, 155 }, { "M_EPI3", 31, 59 }, { "M_MSENS", 125, 139 }, { NULL, 0, 0 },
}, k_skill[] = { { "M_SKILL", 99, 155 }, { NULL, 0, 0 } }, k_respawn[] = {
    { "M_RDTHIS", 0, 29 }, { "M_MSENS", 125, 139 }, { "M_OPTION", 17, 31 }, { "M_DETAIL", 139, 153 }, { "M_NGAME", 28, 44 }, { "M_EPI3", 59, 74 }, { NULL, 0, 0 },
}, k_time[] = { { "M_RDTHIS", 64, 79 }, { "M_RDTHIS", 93, 98 }, { "M_HURT", 65, 94 }, { NULL, 0, 0 } }, k_min[] = {
    { "M_HURT", 65, 80 }, { "M_EPI1", 130, 151 }, { NULL, 0, 0 },
}, k_e[] = { { "M_ENDGAM", 0, 16 }, { NULL, 0, 0 } }, k_m[] = { { "M_MSENS", 0, 15 }, { NULL, 0, 0 } };

static int wide(const piece_t *k)
{
    int w = 0;
    for (; k->of; ++k) w += k->to - k->from;
    return w;
}

static void word(const piece_t *k, int x, int y)
{
    for (; k->of; ++k) {
        const patch_t *p = W_CacheLumpName(k->of, PU_CACHE);
        for (int c = k->from; c < k->to && c < SHORT(p->width); ++c, ++x)
            for (const byte *b = (const byte *)p + LONG(p->columnofs[c]); b[0] != 0xff; b += b[1] + 4)
                for (int j = 0; j < b[1]; ++j) screens[0][(y - SHORT(p->topoffset) + b[0] + j) * SCREENWIDTH + x] = b[3 + j];
    }
}

/* A menu, and under it how the Recon works it. */
#define HINT_Y    (DOOM_H - 9)
static bool on_slider(void) { return menuactive && !messageToPrint && currentMenu->menuitems[itemOn].status == 2; }

static bool s_going;                          /* USR1 or a finger is held on: two seconds more, and it is out of DOOM */
static void hint(const char *t)               /* ... on black: the status bar's own letters are there */
{
    memset(screens[0] + (HINT_Y - 1) * DOOM_W, 0, (size_t)(DOOM_H - HINT_Y + 1) * DOOM_W);
    say(HINT_Y, t);
}

static char s_told[64];                       /* what came of a pick, there for three seconds */
static int s_toldAt;
static void told(const char *t)
{
    strncpy(s_told, t, sizeof s_told - 1);
    s_toldAt = s_beat;
}
static bool on_grid(void);
static void draw_grid(void);
static bool live(void) { return usergame && !demoplayback; }         /* a game is on, not the title or its demos */
static void draw_going(void) { hint(live() && !s_match ? "keep holding: save and exit" : "keep holding: exit"); }

static void draw_missing(void)                /* (over the tally, the story; a level has it at its top) */
{
    const char *const who = missing();
    if (who) say(DOOM_H / 2 - 4, who);
}

static void draw_menu(void)
{
    if (messageToPrint) {
        draw_question();
        return;
    }
    if (on_grid()) draw_grid();
    else M_Drawer();
    if (s_going) draw_going();
    else if (s_told[0] && s_beat - s_toldAt < 3 * TICRATE) hint(s_told);
    else if (currentMenu == &MainDef) hint(live() ? "hold: pick     usr1 2 seconds: play on" : "hold: pick     usr1 2 seconds: exit");
    else hint(on_slider() ? "slide it, or hold usr2     usr1 2 seconds: back" : "hold: pick     usr1 2 seconds: back");
}

/* READ THIS: a page of the Recon's own first, how it is played here, then DOOM's. */
static bool s_read;                           /* ... that one has been read */
static bool help_page(void) { return menuactive && !messageToPrint && (currentMenu == &ReadDef1 || currentMenu == &ReadDef2); }
static bool help_ours(void) { return help_page() && currentMenu->routine == M_DrawReadThis1 && !s_read; }

static void draw_help(void)
{
    static const struct { const char *what, *does; } k[] = {
        { "tilt", "walk and turn" }, { "usr1", "open" }, { "usr1 held, tilt", "step sideways" }, { "usr2", "shoot" },
        { "swipe left, right", "weapon" }, { "swipe up, down", "map, menu" }, { "tap the map", "zoom, marks" },
        { "usr1 or finger", "2 sec: back" }, { "... held on", "4 sec: exit" }, { "usr2 2 seconds", "quit" },
    };
    draw_logo(0);
    for (unsigned i = 0; i < sizeof k / sizeof *k; ++i) {
        const int y = LOGO_H + 4 + (int)i * 9;
        M_WriteText(150 - M_StringWidth((char *)k[i].what), y, (char *)k[i].what);
        M_WriteText(166, y, (char *)k[i].does);
    }
    if (s_going) draw_going();
    else hint("hold: more     usr1 2 seconds: back");
}

/* What a player typed, as pages of cells: DOOM's codes, from OPTIONS, each in a frame like a saved game's name, and
 * under it what it does, three to a row; levels and songs two to a row, the name beside it. The one picked is typed
 * for him, a letter at a time, so what comes of it and what DOOM says to it are DOOM's own. One that is on is green.
 * The last one is F11, how light the picture is. */
#define CELL_Y    17
#define CELLS     12                          /* on a page, at most; of levels 10 */
#define LEVELS    10
enum { G_CODES, G_POWERS, G_LEVELS, G_SONGS, G_MAPS, GRIDS };     /* (MAPS: a match's level, from its page) */
enum { C_GOD, C_ALL, C_GUNS, C_WALLS, C_SAW, C_POWERS, C_MAP, C_WHERE, C_LEVEL, C_SONG, C_LIGHT };
typedef struct { char code[12]; const char *what; bool on; } cell_t;
static const struct { const char *code, *what; } k_codes[] = {
    { "iddqd", "god mode" }, { "idkfa", "guns, keys" }, { "idfa", "guns" }, { "idspispopd", "no walls" }, { "idchoppers", "chainsaw" },
    { "idbehold", "power-ups" }, { "iddt", "whole map" }, { "idmypos", "where i am" }, { "idclev", "level" }, { "idmus", "music" },
    { "f11", "brightness" },
}, k_powers[] = {                             /* powertype_t's order */
    { "idbeholdv", "no harm" }, { "idbeholds", "strength" }, { "idbeholdi", "unseen" }, { "idbeholdr", "suit" }, { "idbeholda", "whole map" },
    { "idbeholdl", "light" },
};
enum { CODES = sizeof k_codes / sizeof *k_codes, POWERS = sizeof k_powers / sizeof *k_powers };

static menu_t s_grid[GRIDS];
static menuitem_t s_cells[CELLS];
static struct { byte e, m; } s_levels[36];    /* the levels, or the songs, this game file has (DOOM II: e 0) */
static int s_levelsN, s_level0;               /* how many; the first one on the page */

static bool on_grid(void) { return menuactive && !messageToPrint && currentMenu >= s_grid && currentMenu < s_grid + GRIDS; }
static bool by_two(void) { return currentMenu >= &s_grid[G_LEVELS]; }       /* (that page is up) */
static const doom_rules_t *lobby_rules(void);
static void lobby_level(int e, int m);
static menu_t s_lobby;
static int cell_cols(void) { return by_two() ? 2 : 3; }
static int cell_w(void) { return by_two() ? 160 : 106; }
static int cell_h(void) { return by_two() ? 23 : 29; }
static bool in_game(void) { return usergame && !demoplayback && gamestate == GS_LEVEL; }

static void type(const char *t)
{
    for (; *t; ++t) {
        event_t e = { ev_keydown, *t, 0, 0 };
        ST_Responder(&e);
    }
}

/* How light the picture is (F11, and LIGHT in OPTIONS), in steps DOOM has and the Recon's on top of them
 * (doom_host_t.gamma, light). */
static const struct { byte gamma, light; } k_bright[] = { { 1, 0 }, { 2, 1 }, { 3, 1 }, { 3, 3 }, { 4, 3 }, { 4, 5 }, { 5, 5 } };
enum { BRIGHTS = sizeof k_bright / sizeof *k_bright };
static int s_bright = -1;                     /* ... the one picked; -1: as the host has it */

static void bright(int to)
{
    s_bright = to;
    H->gamma = k_bright[to].gamma;
    H->light = k_bright[to].light;
}

static int bright_at(void)                    /* ... the step it is on */
{
    int at = 0;
    while (at < BRIGHTS - 1 && k_bright[at].gamma * 8 + k_bright[at].light < H->gamma * 8 + H->light) ++at;
    return at;
}

static void brighter(void)
{
    static char t[] = "brightness 1 of 7";
    bright((bright_at() + 1) % BRIGHTS);
    t[11] = (char)('1' + s_bright);
    told(t);
}

static int level_cells(void)                  /* how many of them on this page */
{
    const int most = s_levelsN > LEVELS - 1 ? LEVELS - 2 : LEVELS - 1, n = s_levelsN - s_level0;
    return n < most ? n : most;
}

static cell_t cell(int i)
{
    const player_t *pl = &players[consoleplayer];
    const int g = (int)(currentMenu - s_grid), last = currentMenu->numitems - 1;
    cell_t c = { "back", "", false };
    if (i == last) return c;
    if (g == G_CODES || g == G_POWERS) {
        strcpy(c.code, g == G_CODES ? k_codes[i].code : k_powers[i].code);
        c.what = g == G_CODES ? k_codes[i].what : k_powers[i].what;
        if (!in_game()) return c;
        if (g == G_POWERS) c.on = pl->powers[i] > (i != pw_strength && i != pw_allmap);       /* (one that is on its way out is at 1) */
        else c.on = i == C_GOD ? pl->cheats & CF_GODMODE : i == C_WALLS ? pl->cheats & CF_NOCLIP : i == C_MAP && cheating;
        return c;
    }
    if (i >= level_cells()) {
        strcpy(c.code, "more");
        return c;
    }
    const int e = s_levels[s_level0 + i].e, m = s_levels[s_level0 + i].m;
    if (e) strcpy(c.code, "e0m0"), c.code[1] = (char)('0' + e), c.code[3] = (char)('0' + m);
    else strcpy(c.code, "map00"), c.code[3] = (char)('0' + m / 10), c.code[4] = (char)('0' + m % 10);
    if (g == G_MAPS) c.on = lobby_rules()->map == m && (!e || lobby_rules()->episode == e);
    if (g == G_SONGS && !e) c.what = S_music[mus_runnin + m - 1].name;
    else {                                    /* ("E1M1: Hangar") */
        const char *const name = e ? mapnames[(e - 1) * 9 + m - 1] : mapnames2[m - 1], *const at = strstr(name, ": ");
        c.what = at ? at + 2 : name;
    }
    return c;
}

/* DOOM's small letters from x on, as M_WriteText; green: one that is on. Its end. */
static int letters(int x, int y, const char *t, int n, bool green)
{
    for (; n && *t; ++t, --n) {
        const int c = doom_toupper(*t) - HU_FONTSTART;
        if (c < 0 || c >= HU_FONTSIZE) { x += 4; continue; }
        const patch_t *p = hu_font[c];
        const int w = SHORT(p->width);
        if (x + w > SCREENWIDTH) break;
        for (int i = 0; i < w; ++i)
            for (const byte *b = (const byte *)p + LONG(p->columnofs[i]); b[0] != 0xff; b += b[1] + 4)
                for (int k = 0; k < b[1]; ++k) {
                    const byte v = b[3 + k];
                    screens[0][(y + b[0] + k - SHORT(p->topoffset)) * SCREENWIDTH + x + i - SHORT(p->leftoffset)] = green && v >= 176 && v < 192 ? (byte)(v - 64) : v;
                }
        x += w;
    }
    return x;
}

static void draw_grid(void)
{
    const int g = (int)(currentMenu - s_grid), cols = cell_cols();
    inhelpscreens = false;
    if (g == G_CODES) word(k_cheats, (DOOM_W - CHEATS_W) / 2, 1);
    else if (g == G_MAPS) word(k_level, (DOOM_W - wide(k_level)) / 2, 1);
    else {
        const char *const t = k_codes[g == G_POWERS ? C_POWERS : g == G_LEVELS ? C_LEVEL : C_SONG].code;
        big((DOOM_W - 2 * M_StringWidth((char *)t)) / 2, 1, t);
    }
    for (int i = 0; i < currentMenu->numitems; ++i) {
        const cell_t c = cell(i);
        const int x = i % cols * cell_w() + 26, y = CELL_Y + i / cols * cell_h() + 5, frame = by_two() ? 5 : 10;
        for (int k = -1; k <= frame; ++k)
            V_DrawPatchDirect(x + 8 * k, y + 7, 0, W_CacheLumpName(k < 0 ? "M_LSLEFT" : k < frame ? "M_LSCNTR" : "M_LSRGHT", PU_CACHE));
        letters(x, y, c.code, -1, c.on);
        if (i == itemOn) V_DrawPatchDirect(x - 25, y - 5, 0, W_CacheLumpName(skullName[whichSkull], PU_CACHE));
        if (!by_two()) {
            letters(x, y + 13, c.what, -1, c.on);
            continue;
        }
        const int nx = x + 49, whole = M_StringWidth((char *)c.what), room = cell_w() - 26 - 49;
        int cut = 0, most = whole;            /* a long name in two lines, as even as they come */
        for (int k = 0; whole > room && c.what[k]; ++k) {
            if (c.what[k] != ' ') continue;
            const int after = M_StringWidth((char *)c.what + k + 1), before = whole - after - 4;
            if ((after > before ? after : before) < most) most = after > before ? after : before, cut = k;
        }
        letters(nx, cut ? y - 4 : y, c.what, cut ? cut : -1, c.on);
        if (cut) letters(nx, y + 5, c.what + cut + 1, -1, c.on);
    }
}

static void grid_open(int g);

static void cell_pick(int i)
{
    const int g = (int)(currentMenu - s_grid);
    player_t *const pl = &players[consoleplayer];
    char t[12];
    if (i == currentMenu->numitems - 1) {
        M_SetupNextMenu(currentMenu->prevMenu);
        return;
    }
    if (g == G_CODES && i == C_LIGHT) {
        brighter();
        return;
    }
    if (g != G_MAPS && !in_game()) {          /* (DOOM takes them in a game only) */
        told("start a game first");
        S_StartSound(0, sfx_oof);
        return;
    }
    pl->message = NULL;
    if (g == G_CODES && i == C_POWERS) grid_open(G_POWERS);
    else if (g == G_CODES && (i == C_LEVEL || i == C_SONG)) grid_open(i == C_LEVEL ? G_LEVELS : G_SONGS);
    else if (g == G_CODES && i == C_MAP) {    /* (DOOM takes this one on its map only) */
        cheating = (cheating + 1) % 3;
        told(!cheating ? "the map as you saw it" : cheating == 1 ? "the whole map" : "the whole map, and what is in it");
    } else if (g == G_CODES) type(k_codes[i].code);
    else if (g == G_POWERS) type(k_powers[i].code);
    else if (i >= level_cells()) {
        s_level0 = s_level0 + level_cells() < s_levelsN ? s_level0 + level_cells() : 0;
        currentMenu->numitems = (short)(level_cells() + 2);
        itemOn = (short)(currentMenu->numitems - 2);
    } else {
        const int e = s_levels[s_level0 + i].e, m = s_levels[s_level0 + i].m;
        if (g == G_MAPS) {
            lobby_level(e, m);
            return;
        }
        strcpy(t, k_codes[g == G_LEVELS ? C_LEVEL : C_SONG].code);
        const size_t n = strlen(t);
        t[n] = (char)('0' + (e ? e : m / 10));
        t[n + 1] = (char)('0' + m % 10);
        t[n + 2] = 0;
        type(t);
        if (g == G_LEVELS) M_ClearMenus();
    }
    if (pl->message) told(pl->message);       /* DOOM's own words: there, not over the game behind it */
    pl->message = NULL;
}

static void grid_open(int g)
{
    int n = g == G_CODES ? CODES : POWERS;
    if (g >= G_LEVELS) {
        const bool two = gamemode == commercial, songs = g == G_SONGS;
        s_levelsN = s_level0 = 0;
        for (int e = two ? 0 : 1; e <= (two ? 0 : songs ? 3 : 4); ++e)
            for (int m = 1; m <= (two ? 32 : 9); ++m) {
                char t[9] = "e0m0";
                if (two) strcpy(t, "map00"), t[3] = (char)('0' + m / 10), t[4] = (char)('0' + m % 10);
                else t[1] = (char)('0' + e), t[3] = (char)('0' + m);
                if (songs) strcpy(t, "d_"), strncat(t, S_music[two ? mus_runnin + m - 1 : mus_e1m1 + (e - 1) * 9 + m - 1].name, 6);
                if (W_CheckNumForName(t) < 0) continue;
                s_levels[s_levelsN].e = (byte)e;
                s_levels[s_levelsN++].m = (byte)m;
            }
        n = level_cells() + (s_levelsN > LEVELS - 1);
    }
    for (int i = 0; i < CELLS; ++i) s_cells[i] = (menuitem_t){ 1, "", cell_pick, 0 };
    s_grid[g].numitems = (short)(n + 1);
    s_grid[g].prevMenu = g == G_CODES ? &OptionsDef : g == G_MAPS ? &s_lobby : &s_grid[G_CODES];
    s_grid[g].menuitems = s_cells;
    if (s_grid[g].lastOn > n) s_grid[g].lastOn = 0;
    M_SetupNextMenu(&s_grid[g]);
}

static void own_cheats(int choice)
{
    (void)choice;
    if (!s_match) {
        grid_open(G_CODES);
        return;
    }
    told("no codes in a match");
    S_StartSound(0, sfx_oof);
}

/* OPTIONS as DOOM had it (PureDOOM's has a crosshair, running all the time and a page for the mouse in it), each
 * slider beside its name, with LIGHT (DOOM had that on F11) and CHEATS; they take the room of its title. (MOUSE)
 * SENSITIVITY is the tilt's here: how little of it is enough (doom_host_t.sense). */
enum { O_END, O_SAYS, O_DETAIL, O_SIZE, O_LIGHT, O_SENSE, O_SOUND, O_CHEATS, OPTIONS };
#define OPTION_Y  5
#define THERMO_X  206

static void own_detail(int choice)
{
    (void)choice;
    detailLevel = !detailLevel;
    players[consoleplayer].message = detailLevel ? DETAILLO : DETAILHI;
}

static void own_end(int choice)               /* (DOOM: "you can't end a netgame!") */
{
    if (s_match) M_StartMessage("do you want to leave the match?\n\n" PRESSYN, match_leave, true);
    else M_EndGame(choice);
}

static void own_light(int choice) { (void)choice; }           /* (slider: every way there is to it ends there) */
static bool lighting(void) { return menuactive && !messageToPrint && currentMenu == &OptionsDef && itemOn == O_LIGHT; }

static void draw_options(void)
{
    const int x = OptionsDef.x, y = OptionsDef.y;
    V_DrawPatchDirect(x + 175, y + LINEHEIGHT * O_DETAIL, 0, W_CacheLumpName(detailNames[detailLevel], PU_CACHE));
    V_DrawPatchDirect(x + 120, y + LINEHEIGHT * O_SAYS, 0, W_CacheLumpName(msgNames[showMessages], PU_CACHE));
    M_DrawThermo(THERMO_X, y + LINEHEIGHT * O_SIZE, 9, screenSize);
    word(k_light, x, y + LINEHEIGHT * O_LIGHT);
    M_DrawThermo(THERMO_X, y + LINEHEIGHT * O_LIGHT, BRIGHTS, bright_at());
    word(k_sensitivity, x, y + LINEHEIGHT * O_SENSE);
    M_DrawThermo(THERMO_X, y + LINEHEIGHT * O_SENSE, 10, mouseSensitivity);
    word(k_cheats, x, y + LINEHEIGHT * O_CHEATS);
}

static menuitem_t s_options[OPTIONS] = {
    { 1, "M_ENDGAM", own_end, 'e' }, { 1, "M_MESSG", M_ChangeMessages, 'm' }, { 1, "M_DETAIL", own_detail, 'g' },
    { 2, "M_SCRNSZ", M_SizeDisplay, 's' }, { 2, "", own_light, 'l' }, { 2, "", M_ChangeSensitivity, 'm' }, { 1, "M_SVOL", M_Sound, 's' }, { 1, "", own_cheats, 'c' },
};

static void draw_main(void) { draw_logo(0); }
static void draw_skill(void)
{
    centred("M_NEWG", 4);
    centred("M_SKILL", 24);
}
static void draw_sound(void)
{
    const int x = SoundDef.x, y = SoundDef.y;
    centred("M_SVOL", 14);
    M_DrawThermo(x, y + LINEHEIGHT * (sfx_vol + 1), 16, snd_SfxVolume);
    M_DrawThermo(x, y + LINEHEIGHT * (music_vol + 1), 16, snd_MusicVolume);
}

/* LOAD GAME: the game as it was left first (own_save), where there is one, then DOOM's six places. */
enum { LOADS = load_end + 1 };
static struct { bool there, ours; byte e, m; } s_last;        /* ours: this run went on with it, or saved it */
static menuitem_t s_loads[LOADS];

static void load_pick(int choice)
{
    if (choice >= s_last.there) {
        M_LoadSelect(choice - s_last.there);
        return;
    }
    s_last.ours = true;
    G_LoadGame(OWN_SAVE);
    M_ClearMenus();
}

static void load_open(int choice)
{
    M_LoadGame(choice);                       /* (reads the names of the six) */
    if (messageToPrint) return;               /* (... or says that a match is on) */
    LoadDef.numitems = (short)(load_end + s_last.there);
    for (int i = 0; i < LoadDef.numitems; ++i)
        s_loads[i] = (menuitem_t){ i < s_last.there ? 1 : DOOM_LoadMenu[i - s_last.there].status, "", load_pick, 0 };
    if (s_last.there || itemOn >= LoadDef.numitems) itemOn = 0;
}

static void save_open(int choice)
{
    if (s_match) M_StartMessage("you can't save a net game!\n\n" PRESSKEY, 0, false);
    else M_SaveGame(choice);
}

static void draw_slots(void)
{
    const bool load = currentMenu == &LoadDef;
    const int own = load && s_last.there, x = currentMenu->x, y = currentMenu->y;
    centred(load ? "M_LOADG" : "M_SAVEG", 2);
    for (int i = 0; i < load_end + own; ++i) {
        M_DrawSaveLoadBorder(x, y + LINEHEIGHT * i);
        if (i >= own) {
            M_WriteText(x, y + LINEHEIGHT * i, savegamestrings[i - own]);
            continue;
        }
        char t[] = "last game: map00";
        if (s_last.e) t[11] = 'e', t[12] = (char)('0' + s_last.e), t[13] = 'm', t[14] = (char)('0' + s_last.m), t[15] = 0;
        else t[14] = (char)('0' + s_last.m / 10), t[15] = (char)('0' + s_last.m % 10);
        M_WriteText(x, y, t);
    }
}

/* NEW GAME: the episodes as DOOM has them, and under them a match between Recons: DEATHMATCH, CO-OP. Each of the two has a
 * page: START, what is played, and who is there, with his marine's face on his colour. The first one to have it up says
 * what is played (doom_meet.h); the others see it on theirs. */
enum { L_START, L_LEVEL, L_MONSTERS, L_SKILL, L_RESPAWN, L_TIME, LINES };
static const byte k_lines[2][LINES + 1] = { { L_START, L_LEVEL, L_SKILL, LINES }, { L_START, L_LEVEL, L_MONSTERS, L_SKILL, L_RESPAWN, L_TIME, LINES } };
static doom_rules_t s_plays[2] = { { DOOM_COOP, 1, 1, sk_medium, 1, 0 }, { DOOM_ALTDEATH, 1, 1, sk_medium, 0, 0 } };       /* co-op's, deathmatch's, as it was last */
static int s_kindOf = 1;                      /* which of the two it is */
static menuitem_t s_lobbyLines[LINES], s_skillLines[5], s_episodes[6], s_two[3];
static menu_t s_skills, s_twoDef;

#define LOBBY_X   34
#define LOBBY_Y   20
#define LOBBY_R   206                         /* what a line is set to ends there */
#define LOBBY_TXT 123

static bool lobby_up(void) { return menuactive && (currentMenu == &s_lobby || currentMenu->prevMenu == &s_lobby); }
static const doom_rules_t *lobby_rules(void) { return s_meet.is ? &s_meet.rules : &s_plays[s_kindOf]; }

static void lobby_no(const char *why)
{
    told(why);
    S_StartSound(0, sfx_oof);
}

static void lobby_set(const doom_rules_t *r)
{
    char t[48];
    if (!s_meet.is || doom_meet_set(&s_meet, r)) {
        s_plays[s_kindOf] = *r;
        return;
    }
    strcpy(t, s_meet.n ? s_meet.names[0] : "");
    strcat(t, " says what is played");
    lobby_no(t);
}

static void lobby_level(int e, int m)
{
    doom_rules_t r = *lobby_rules();
    r.episode = (uint8_t)(e ? e : 1);
    r.map = (uint8_t)m;
    M_SetupNextMenu(&s_lobby);
    lobby_set(&r);
}

static void lobby_skill(int skill)
{
    doom_rules_t r = *lobby_rules();
    r.skill = (uint8_t)skill;
    M_SetupNextMenu(&s_lobby);
    lobby_set(&r);
}

static void lobby_pick(int i)
{
    static const byte k_minutes[] = { 0, 5, 10, 20 };
    const int line = k_lines[s_kindOf][i];
    doom_rules_t r = *lobby_rules();
    unsigned k = 0;
    if (s_match) return;                      /* (it begins) */
    if (s_meet.is == DOOM_MEET_WITH && line != L_START) {
        lobby_set(&r);                        /* (it is another one's to say) */
        return;
    }
    switch (line) {
    case L_START:
        if (s_meet.is == DOOM_MEET_WITH) lobby_no("the first one here starts it");
        else if (!doom_meet_start(&s_meet, (uint16_t)H->dice(H->ctx), H->ms(H->ctx))) lobby_no("nobody else is here yet");
        return;
    case L_LEVEL:
        grid_open(G_MAPS);
        for (k = 0; k < (unsigned)s_levelsN && !(s_levels[k].m == r.map && (!s_levels[k].e || s_levels[k].e == r.episode)); ++k);
        if (k >= (unsigned)s_levelsN) k = 0;
        while (s_level0 + level_cells() <= (int)k) s_level0 += level_cells();
        currentMenu->numitems = (short)(level_cells() + 1 + (s_levelsN > LEVELS - 1));
        itemOn = (short)((int)k - s_level0);
        return;
    case L_SKILL:
        M_SetupNextMenu(&s_skills);
        itemOn = r.skill;
        return;
    case L_MONSTERS:
        r.monsters = !r.monsters;
        break;
    case L_RESPAWN:
        r.kind = r.kind == DOOM_ALTDEATH ? DOOM_DEATHMATCH : DOOM_ALTDEATH;
        break;
    case L_TIME:
        while (k < sizeof k_minutes && k_minutes[k] <= r.minutes) ++k;
        r.minutes = k_minutes[k % sizeof k_minutes];
        break;
    }
    lobby_set(&r);
}

static void lobby_open(int choice)
{
    s_kindOf = currentMenu->menuitems[choice].alphaKey != 'c';
    for (s_lobby.numitems = 0; k_lines[s_kindOf][s_lobby.numitems] != LINES; ++s_lobby.numitems)
        s_lobbyLines[s_lobby.numitems] = (menuitem_t){ 1, "", lobby_pick, 0 };
    s_lobby.prevMenu = currentMenu;
    s_lobby.lastOn = 0;
    M_SetupNextMenu(&s_lobby);
}

static const char *lobby_says(void)           /* ... under the lines: what keeps it, who is there, what the line does */
{
    static const char *const skill[] = { "i'm too young to die", "hey, not too rough", "hurt me plenty", "ultra-violence", "nightmare!" };
    static char t[64];
    const doom_rules_t *const r = lobby_rules();
    uint32_t ms = 0;
    if (s_match) {
        const int i = doom_net_waits(&s_net, &ms, H->ms(H->ctx));
        if (i < 0 || i >= s_meet.n || ms < 1500) return "it begins ...";
        strcpy(t, "waiting for ");
        return strcat(t, s_meet.names[i]);
    }
    if (s_airs == DOOM_AIR_NOKEY) return "no fleet key yet: mesh > security";
    if (s_airs == DOOM_AIR_BUSY) return "the radio is in use for something else";
    if (!s_meet.is) return "the radio comes on ...";
    const int line = currentMenu == &s_lobby ? k_lines[s_kindOf][itemOn] : L_START;
    if (line == L_START && s_meet.odd) {
        static const char *const k[] = { "", "four are in already", "", " has another game file", " has another version of this", " has a match on" };
        strcpy(t, s_meet.oddName);
        if (s_meet.odd == DOOM_ODD_FULL) return k[DOOM_ODD_FULL];
        if (s_meet.odd == DOOM_ODD_PLAYS && !t[0]) return "there is a match on already";
        return strcat(t, s_meet.odd != DOOM_ODD_PAGE ? k[s_meet.odd] : s_kindOf ? " is on co-op's page" : " is on deathmatch's page");
    }
    switch (line) {
    case L_LEVEL: {                           /* ("E1M1: Hangar") */
        const char *const name = gamemode == commercial ? mapnames2[r->map - 1] : mapnames[(r->episode - 1) * 9 + r->map - 1], *const at = strstr(name, ": ");
        return at ? at + 2 : name;
    }
    case L_MONSTERS: return r->monsters ? "the monsters are there too" : "nobody but you";
    case L_SKILL: return skill[r->skill];
    case L_RESPAWN: return r->kind == DOOM_ALTDEATH ? "what is taken comes back" : "guns stay, the rest is taken once";
    case L_TIME: return r->minutes ? "then comes the next level" : "till someone finds the exit";
    }
    if (s_meet.n < 2 && s_strange && H->ms(H->ctx) - s_strange < 5000) return "one near has another fleet key";
    if (s_meet.is == DOOM_MEET_LOOKS) return "looking for the others ...";
    if (s_meet.is == DOOM_MEET_WITH) return strcat(strcpy(t, s_meet.names[0]), " starts it");
    return s_meet.n > 1 ? "start it when all are here" : "open this page on another recon";
}

static void on_off(int x, int y, bool on)     /* (ends at x) */
{
    patch_t *const p = W_CacheLumpName(msgNames[on], PU_CACHE);
    V_DrawPatchDirect(x - SHORT(p->width), y, 0, p);
}

static int number(int x, int y, int v);

static void draw_lobby(void)
{
    static const piece_t *const k[LINES] = { k_start, k_level, k_monsters, k_skill, k_respawn, k_time };
    const piece_t *const title = s_kindOf ? k_deathmatch : k_coop;
    const doom_rules_t *const r = lobby_rules();
    word(title, (DOOM_W - wide(title)) / 2, 1);
    for (int i = 0; i < s_lobby.numitems; ++i) {
        const int line = k_lines[s_kindOf][i], y = LOBBY_Y + i * LINEHEIGHT;
        int x = LOBBY_R;
        word(k[line], LOBBY_X, y);
        if (line == L_LEVEL) {
            x = number(x, y, r->map);
            if (gamemode == commercial) continue;
            word(k_m, x -= wide(k_m), y);
            x = number(x, y, r->episode);
            word(k_e, x - wide(k_e), y);
        } else if (line == L_SKILL) number(x, y, r->skill + 1);
        else if (line == L_TIME && r->minutes) {
            word(k_min, x -= wide(k_min), y);
            number(x - 3, y, r->minutes);
        } else if (line != L_START) on_off(x, y, line == L_MONSTERS ? r->monsters : line == L_RESPAWN && r->kind == DOOM_ALTDEATH);
    }
    const bool met = s_meet.is || s_match;
    for (int i = 0; i < (met ? s_meet.n : 1); ++i) {
        char back[] = "STFB0";
        const char *const who = met && i != s_meet.seat ? s_meet.names[i] : "you";
        const int x = 220 + i % 2 * 50, y = 22 + i / 2 * 47, w = M_StringWidth((char *)who);
        back[4] = (char)('0' + i);
        V_DrawPatchDirect(x, y, 0, W_CacheLumpName(back, PU_STATIC));        /* (the status bar holds on to these) */
        V_DrawPatchDirect(x, y, 0, W_CacheLumpName("STFST01", PU_STATIC));
        M_WriteText(x + 17 - w / 2, y + 33, (char *)who);
    }
    say(LOBBY_TXT, lobby_says());
}

static void draw_skills(void) { centred("M_SKILL", 24); }

static void draw_matches(const menu_t *of)    /* the two lines of them, the last ones there */
{
    const int y = of->y + (of->numitems - 2) * LINEHEIGHT;
    word(k_deathmatch, of->x, y);
    word(k_coop, of->x, y + LINEHEIGHT);
}

static void draw_episodes(void)
{
    centred("M_EPISOD", EpiDef.y - 28);
    if (H->air) draw_matches(&EpiDef);
}

static void draw_two(void)                    /* DOOM II has no episodes: its NEW GAME, and the two */
{
    centred("M_NEWG", 18);
    draw_matches(&s_twoDef);
}

static void new_open(int choice)
{
    if (s_match || gamemode != commercial || !H->air) M_NewGame(choice);
    else M_SetupNextMenu(&s_twoDef);
}

static void own_matches(void)
{
    const int n = EpiDef.numitems;            /* (as many as this game file has) */
    if (!H->air) return;
    for (int i = 0; i < n; ++i) s_episodes[i] = EpiDef.menuitems[i];
    s_two[0] = (menuitem_t){ 1, "M_NGAME", M_NewGame, 'n' };
    s_episodes[n] = s_two[1] = (menuitem_t){ 1, "", lobby_open, 'd' };
    s_episodes[n + 1] = s_two[2] = (menuitem_t){ 1, "", lobby_open, 'c' };
    EpiDef.menuitems = s_episodes;
    EpiDef.numitems = (short)(n + 2);
    if (n + 2 > 5) EpiDef.y = 40;
    s_twoDef = (menu_t){ 3, &MainDef, s_two, draw_two, 48, 46, 0 };
    s_lobby = (menu_t){ 1, &EpiDef, s_lobbyLines, draw_lobby, LOBBY_X, LOBBY_Y, 0 };
    s_skills = NewDef;
    for (int i = 0; i < 5; ++i) s_skillLines[i] = NewGameMenu[i], s_skillLines[i].routine = lobby_skill;
    s_skills.menuitems = s_skillLines;
    s_skills.prevMenu = &s_lobby;
    s_skills.routine = draw_skills;
    MainMenu[newgame].routine = new_open;
}

static void own_menus(void)
{
    OptionsMenu = s_options;
    OptionsDef.numitems = OPTIONS;
    OptionsDef.menuitems = s_options;
    LoadDef.menuitems = s_loads;
    MainMenu[loadgame].routine = load_open;
    MainMenu[savegame].routine = save_open;
    static const struct { menu_t *of; void (*draw)(void); byte x, y; } k[] = {
        { &MainDef, draw_main, 97, LOGO_H }, { &EpiDef, draw_episodes, 48, 46 }, { &NewDef, draw_skill, 48, 46 }, { &OptionsDef, draw_options, 60, OPTION_Y },
        { &SoundDef, draw_sound, 80, 40 }, { &LoadDef, draw_slots, 72, 22 }, { &SaveDef, draw_slots, 72, 22 },
    };
    for (unsigned i = 0; i < sizeof k / sizeof *k; ++i) {
        k[i].of->routine = k[i].draw;
        k[i].of->x = k[i].x;
        k[i].of->y = k[i].y;
    }
    crosshair = always_run = 0;
    make_logo();
    own_matches();
}

/* ------------------------------------------------------------------ drawing */

/* The numbers over the whole view (SCREEN SIZE at its largest): health, armour, the weapon's ammo, the keys,
 * clear of the panel's round corners. */
static int number(int x, int y, int v)        /* its last digit ends at x */
{
    if (v < 0) v = 0;
    do {
        patch_t *p = tallnum[v % 10];
        x -= SHORT(p->width);
        V_DrawPatch(x, y, 0, p);
        v /= 10;
    } while (v);
    return x;
}

static void draw_numbers(void)
{
    const player_t *pl = &players[displayplayer];
    const int y = DOOM_H - 24;
    number(66, y, pl->health);
    V_DrawPatch(66, y, 0, tallpercent);
    if (pl->armorpoints) {
        number(66, y - 20, pl->armorpoints);          /* over the health: the middle is the weapon's */
        V_DrawPatch(66, y - 20, 0, tallpercent);
    }
    const ammotype_t a = weaponinfo[pl->readyweapon].ammo;
    if (a != am_noammo) number(DOOM_W - 20, y, pl->ammo[a]);
    for (int i = 0, x = DOOM_W - 20; i < 3; ++i) {
        const int k = pl->cards[i + 3] ? i + 3 : pl->cards[i] ? i : -1;
        if (k >= 0) V_DrawPatch(x -= 10, y - 10, 0, keys[k]);
    }
}

/* What DOOM's keyboard did on the level map, as eight keys on the glass: a tap on the map brings them, one beside
 * them, or six seconds without one, and they are gone. They lie over the map's foot and DOOM's status bar; the game
 * goes on. With FOLLOW off the tilt moves the map, as the arrows did, and so does a finger, and the player stands. */
enum { K_IN, K_OUT, K_ALL, K_FOLLOW, K_GRID, K_MARK, K_CLEAR, K_CLOSE, KEYS };
#define KEY_W     (DOOM_W / 4)
#define KEY_H     ((DOOM_H - DOOM_KEYS_Y) / 2)
#define KEYS_TICS (6 * TICRATE)
#define ZOOM_TICS 8                           /* the shortest touch zooms this long: 17 % */
static bool s_keys;                           /* they are there ... */
static int s_keysAt;                          /* ... touched last (s_beat) */
static int s_key = -1;                        /* the one a finger is on */
_Static_assert(DOOM_KEYS_Y + (DOOM_H - DOOM_KEYS_Y) / 2 == VIEW_H, "the second row lies where the status bar is");

static void draw_keys(void)
{
    static const char *const t[KEYS][2] = {
        { "zoom", "in" }, { "zoom", "out" }, { "whole", "map" }, { "follow", "on" }, { "grid", "off" }, { "mark", "here" }, { "marks", "away" },
        { "close", "" },
    };
    for (int k = 0; k < KEYS; ++k) {
        const int x = k % 4 * KEY_W, y = k < 4 ? DOOM_KEYS_Y : 168;      /* (the second row is the status bar's: row8) */
        const bool lit = k == s_key || (k == K_FOLLOW && !followplayer) || (k == K_GRID && grid);
        for (int r = 0; r < KEY_H; ++r) {
            byte *d = screens[0] + (y + r) * SCREENWIDTH + x;
            memset(d, !r ? 103 : r == KEY_H - 1 ? 0 : k == s_key ? 106 : 110, KEY_W);        /* (DOOM's greys) */
            d[0] = 103;
            d[KEY_W - 1] = 0;
        }
        const char *const b = k == K_FOLLOW && !followplayer ? "off" : k == K_GRID && grid ? "on" : t[k][1];
        const int h = b[0] ? 8 : 12;
        letters(x + (KEY_W - M_StringWidth((char *)t[k][0])) / 2, y + h, t[k][0], -1, lit);
        letters(x + (KEY_W - M_StringWidth((char *)b)) / 2, y + h + 10, b, -1, lit);
    }
}

static void draw_level(void)
{
    const bool bar = !full_view() || automapactive, full = !s_barred;      /* (the last level picture had none) */
    if (viewheight != view_rows()) fit_view();
    if (automapactive) {
        AM_Drawer();
        memset(screens[0] + finit_height * DOOM_W, 0, (size_t)(VIEW_H - finit_height) * DOOM_W);
    }
    w_title.x = 4;                            /* the level's name, under the map */
    w_title.y = VIEW_H - 1 - SHORT(hu_font[0]->height);
    ST_Drawer(!bar, s_bar || (bar && full));
    s_barred = bar;
    s_bar = false;
    if (!automapactive) {
        player_t *pl = &players[displayplayer];
        const fixed_t lift = (full_view() ? (168 - DOOM_H) / 2 : GUN_LIFT) * FRACUNIT;
        for (int i = 0; i < NUMPSPRITES; ++i) pl->psprites[i].sy -= lift;
        const int lit = pl->extralight;
        const angle_t looks = pl->mo->angle;
        pl->extralight += H->light;           /* a small screen, looked at in daylight */
        pl->mo->angle += turned();            /* (a match runs them a little later: the view is not to wait for that) */
        R_RenderPlayerView(pl);
        pl->mo->angle = looks;
        pl->extralight = lit;
        for (int i = 0; i < NUMPSPRITES; ++i) pl->psprites[i].sy += lift;
        if (full_view()) draw_numbers();
    }
    w_message.l[0].y = 4;                     /* the middle: the panel's corners are round */
    w_message.l[0].x = (DOOM_W - M_StringWidth(w_message.l[0].l)) / 2;
    if (w_message.l[0].x < 0) w_message.l[0].x = 0;
    HU_Drawer();
    const char *const who = missing();
    if (who) say(message_on ? 14 : 4, who);
    if (s_keys && automapactive) draw_keys();
}

static bool game_on(void);
static void look_round(void);

/* With a menu over it a level stands still (P_Ticker), all but its status bar and what it says at the top: this one
 * would come out as the last one did, all of it. */
static bool level_still(void)
{
    static int was[40];
    const player_t *p = &players[displayplayer];
    const hu_textline_t *says = &w_message.l[w_message.cl];
    int now[40] = { leveltime, gameepisode << 8 | gamemap, H->light, screenblocks, detailLevel || H->low, st_faceindex, p->health, p->armorpoints,
                    p->armortype, p->readyweapon, p->damagecount, p->bonuscount, p->fixedcolormap, message_on, says->len, st_gamestate }, n = 16;
    for (int i = 0; i < says->len; ++i) now[n] = (int)((unsigned)now[n] * 31u + (unsigned)says->l[i]);
    ++n;
    for (int i = 0; i < NUMAMMO; ++i) now[n++] = p->ammo[i] << 16 | p->maxammo[i];
    for (int i = 0; i < NUMWEAPONS; ++i) now[n] |= !!p->weaponowned[i] << i;
    for (int i = 0; i < NUMCARDS; ++i) now[n] |= !!p->cards[i] << (16 + i);
    ++n;
    for (int i = 0; i < NUMPOWERS; ++i) now[n++] = p->powers[i];
    const bool same = !memcmp(was, now, sizeof was);
    memcpy(was, now, sizeof was);
    return same && s_keep && s_kind == P_GAME && (menuactive || messageToPrint) && usergame && !demoplayback && !s_match && !automapactive && !s_bar;
}

/* The story, its letters at their own size: DOOM types it on 200 rows, so it rolls up a line at a time once it
 * comes to the foot of these. */
static void draw_story(void)
{
    int n = (finalecount - 10) / TEXTSPEED, foot = 10 + 11 + 5;
    for (const char *t = finaletext; n > 0 && *t; ++t, --n) foot += *t == '\n' ? 11 : 0;
    F_Drawer();
    s_kind = P_STORY;
    s_top = foot <= DOOM_H ? 0 : foot < SCREENHEIGHT ? foot - DOOM_H : SCREENHEIGHT - DOOM_H;
}

/* D_Display: the state's picture, the menu over it, and the melt from one state's to the next. */
static void draw(void)
{
    static gamestate_t was = -1;
    static const char *page;                  /* the title's, the one that stands in screens[0] */
    s_layer = s_still = false;

    if (s_melt) {                             /* (no menu opens meanwhile) */
        emit();
        return;
    }

    if (screenblocks < 10) {                  /* SCREEN SIZE: with the bar or without, no smaller views */
        screenblocks = 10;
        screenSize = screenblocks - 3;
        R_SetViewSize(screenblocks, setdetail);
    }
    if (setdetail != (detailLevel || H->low)) R_SetViewSize(screenblocks, detailLevel || H->low);
    if (setsizeneeded) {
        R_ExecuteSetViewSize();
        fit_view();
        s_bar = true;
    }

    /* (under a menu the next picture is there at once: the menu's two grounds are where the melt has its pictures) */
    const bool melt = gamestate != wipegamestate && s_kind != P_NONE && gametic && !menuactive && !messageToPrint;
    if (melt) {                               /* what is on the glass, for the melt to start from */
        to_pic(s_pic);
        byte *const real = screens[0];
        screens[0] = s_pic;
        wipe_StartScreen(0, 0, DOOM_W, DOOM_H);
        screens[0] = real;
    }
    if (was != gamestate) s_bar = true;

    switch (gamestate) {
    case GS_LEVEL:
        if (!gametic) return;
        if (!level_still()) draw_level();
        s_kind = P_GAME;
        break;
    case GS_INTERMISSION:                     /* (over, its pictures are given back, and DOOM would draw them once more) */
        if (gameaction == ga_nothing) WI_Drawer();
        s_kind = P_WHOLE;
        break;
    case GS_FINALE:
        if (!finalestage) draw_story();
        else F_Drawer(), s_kind = P_WHOLE;
        break;
    case GS_DEMOSCREEN:
        if (!s_keep || s_kind != P_WHOLE || page != pagename) D_PageDrawer(), s_paged = false;
        s_kind = P_WHOLE;
        s_still = true;
        break;
    }
    page = s_still ? pagename : NULL;
    if (gamestate != was && gamestate != GS_LEVEL) I_SetPalette(W_CacheLumpName("PLAYPAL", PU_CACHE));
    was = wipegamestate = gamestate;
    if (game_on() && !automapactive) look_round();
    spent(DOOM_T_VIEW);

    if (melt) {
        to_pic(s_pic);
        byte *const real = screens[0];
        screens[0] = s_pic;
        wipe_EndScreen(0, 0, DOOM_W, DOOM_H);
        screens[0] = real;
        s_kind = P_FIT;
        s_melt = true;
        emit();
        return;
    }

    if (help_page() && !help_ours()) {        /* DOOM's own page, a whole picture */
        M_Drawer();
        s_kind = P_WHOLE;
        s_bar = true;
        s_still = false;
        page = NULL;
    } else if (help_ours()) layer(draw_help);
    else if (menuactive || messageToPrint) layer(draw_menu);
    else if (s_going) layer(draw_going);
    else if (gamestate != GS_LEVEL && missing()) layer(draw_missing);
    spent(DOOM_T_MENU);
    emit();
}

/* The melt n tics on (D_UpdateWipe, on the Recon's rows). */
static void melt(int n)
{
    byte *const real = screens[0];
    screens[0] = s_pic;
    const bool done = wipe_ScreenWipe(wipe_Melt, 0, 0, DOOM_W, DOOM_H, n);
    screens[0] = real;
    if (done) s_melt = false;
}

/* ------------------------------------------------------------------ the controls */

#define TURN_MAX  1280                        /* a tic's turn at full tilt: DOOM's quick one, 246 degrees a second */
#define WALK_MAX  0x32                        /* ... its run */
#define SIDE_MAX  0x28                        /* ... its run sideways */
#define DRAG      8                           /* a slider's step: this far along the glass */

static int s_was;                             /* where the game was the last tic (DOOM_AT_*) */
static uint8_t s_uses;                        /* presses of USE still to make */
static bool s_usewas;
static int s_dead;                            /* tics dead */
static struct { bool on, drag, beside; int x, v, was; } s_finger;      /* on a menu: since it is on this line; beside: it came down on none; was: the line before it came */
static bool s_middle = true;                  /* play goes on after a menu, or begins: the tilt's middle is to be taken */
static int s_fight;                           /* when something last fought (gametic) */
static const char *s_asked;                   /* the question up ... */
static int s_askedAt;                         /* ... since */
static int s_ammo[NUMAMMO];                   /* what there was before USR2 went down */
static bool s_held;                           /* the question whether to leave is USR2's, held */
static uint32_t s_bye;                        /* ... was answered yes: when (now_us), 0 never */

static void key(int k)
{
    event_t e = { ev_keydown, k, 0, 0 };
    D_PostEvent(&e);
    e.type = ev_keyup;
    D_PostEvent(&e);
}

static int place(void)
{
    if (messageToPrint) return DOOM_AT_ASK;
    if (menuactive) return on_slider() && !s_finger.beside ? DOOM_AT_SLIDER : on_grid() ? DOOM_AT_GRID : DOOM_AT_MENU;       /* (the title's games come and go behind it) */
    if (gameaction != ga_nothing) return DOOM_AT_NOWHERE;     /* a game, a level is about to begin */
    if (!usergame || demoplayback) return DOOM_AT_TITLE;
    if (gamestate != GS_LEVEL) return DOOM_AT_BETWEEN;
    return players[consoleplayer].playerstate == PST_DEAD ? DOOM_AT_DEAD : s_keys && automapactive ? DOOM_AT_KEYS : DOOM_AT_PLAY;
}

static int lit(void)                          /* a number for what is highlighted; the map's keys: 1 when a finger moves the map */
{
    if (menuactive && !messageToPrint) return (int)((uintptr_t)currentMenu >> 3 & 0xffffff) * 16 + itemOn;
    return place() == DOOM_AT_KEYS && !followplayer;
}

/* The slider that is highlighted: where it stands; to: there (< 0: as it is). */
static int slider_most(void)
{
    void (*const fn)(int) = currentMenu->menuitems[itemOn].routine;
    return fn == M_SizeDisplay ? 1 : fn == own_light ? BRIGHTS - 1 : fn == M_ChangeSensitivity ? 9 : 15;
}

static int slider(int to)
{
    void (*const fn)(int) = currentMenu->menuitems[itemOn].routine;
    const int was = fn == M_SizeDisplay ? screenblocks >= 11 : fn == own_light ? bright_at() : fn == M_ChangeSensitivity ? mouseSensitivity :
                    fn == M_MusicVol ? snd_MusicVolume : snd_SfxVolume;
    if (to > slider_most()) to = slider_most();
    if (to < 0 || to == was) return was;
    if (fn == M_SizeDisplay) M_SizeDisplay(to ? 1 : 0);       /* (DOOM's smaller ones are not for a screen this size) */
    else if (fn == own_light) bright(to);
    else if (fn == M_ChangeSensitivity) mouseSensitivity = to;
    else if (fn == M_MusicVol) S_SetMusicVolume(to);
    else S_SetSfxVolume(to);
    S_StartSound(0, sfx_stnmov);
    return to;
}

static void light(int line)                   /* the highlight goes there */
{
    if (line == itemOn) return;
    itemOn = (short)line;
    S_StartSound(0, sfx_pstop);
}

/* A finger at x, y: the line under it is highlighted; on a slider's it sets that, dragged sideways. A line is
 * 16 rows, 1.7 mm: it keeps the highlight a little past its edge. */
static void menu_finger(int x, int y)
{
    const bool landed = !s_finger.on;
    s_finger.on = true;
    if (landed) s_finger.drag = false, s_finger.was = itemOn;
    if (on_grid()) {                          /* the cell under it, or the one it has only just left */
        const int w = cell_w(), h = cell_h(), cols = cell_cols(), col = x / w < cols ? x / w : cols - 1;
        const int cx = itemOn % cols * w, cy = CELL_Y + itemOn / cols * h, i = y < CELL_Y ? -1 : (y - CELL_Y) / h * cols + col;
        const bool by = !landed && x >= cx - 4 && x < cx + w + 4 && y >= cy - 4 && y < cy + h + 4;
        if (i >= 0 && i < currentMenu->numitems && !by) light(i);
        return;
    }
    if (!s_finger.drag) {
        const int off = y + 1 - currentMenu->y, n = currentMenu->numitems;
        int line = off < 0 ? -1 : off / LINEHEIGHT;
        if (landed) s_finger.beside = off < 0 || line >= n;   /* (it sets no slider: it may swipe back) */
        if (off >= 0 && line < n) {
            const int in = off % LINEHEIGHT;
            if ((line == itemOn + 1 && in < 3) || (line == itemOn - 1 && in > LINEHEIGHT - 4)) line = itemOn;
            while (line > 0 && currentMenu->menuitems[line].status == -1) --line;      /* a slider's own row */
            if (line != itemOn || landed) {
                light(line);
                s_finger.x = x;
                s_finger.v = on_slider() ? slider(-1) : 0;
            }
        }
    }
    if (!on_slider() || s_finger.beside) return;
    const int most = slider_most(), step = most > 1 ? DRAG : 3 * DRAG, v = s_finger.v + (x - s_finger.x) / step;
    if (doom_abs(x - s_finger.x) >= step) s_finger.drag = true;
    if (s_finger.drag) slider(v < 0 ? 0 : v > most ? most : v);
}

/* DOOM asks something: USR1 yes, USR2 no, a tap what it is on. */
static void ask_input(const doom_pad_t *p)
{
    if (s_asked != messageString) s_asked = messageString, s_askedAt = s_beat, s_answer = -1;
    s_answer = p->x >= 0 ? answer_at(p->y) : -1;
    if (s_beat - s_askedAt < TICRATE / 5) return;             /* (what was pressed as it came was for the game) */
    const int said = p->no || p->back ? 1 : p->yes ? 0 : p->pick ? s_answer : -1;
    if (said < 0) return;
    if (!messageNeedsInput) key(KEY_ENTER);
    else if (said) key('n');
    else {
        if (messageRoutine == M_QuitResponse) s_bye = now_us() | 1;
        if (s_held && messageRoutine == M_QuitResponse && !s_match)           /* the shots it took to ask are not the game's */
            memcpy(players[consoleplayer].ammo, s_ammo, sizeof s_ammo);
        key('y');
    }
}

static void menu_input(const doom_pad_t *p)
{
    if (saveStringEnter) {                    /* SAVE GAME wants a name typed: the level's */
        const char *n = gamemode == commercial ? HU_TITLE2 : HU_TITLE;
        strncpy(savegamestrings[saveSlot], n, SAVESTRINGSIZE - 1);
        savegamestrings[saveSlot][SAVESTRINGSIZE - 1] = 0;
        key(KEY_ENTER);
        return;
    }
    if (!help_page()) s_read = false;
    if (p->x >= 0) menu_finger(p->x, p->y);
    else {
        if (s_finger.on && p->back) itemOn = (short)s_finger.was;      /* (a swipe: it only went over that line) */
        s_finger.on = s_finger.beside = false;
    }
    for (int i = p->step; i; i += i < 0 ? 1 : -1) {
        int to = itemOn;
        do to = i < 0 ? to ? to - 1 : currentMenu->numitems - 1 : to + 1 < currentMenu->numitems ? to + 1 : 0;
        while (currentMenu->menuitems[to].status == -1);
        light(to);
    }
    if (p->home && !currentMenu->prevMenu && !live()) stop(DOOM_QUIT, NULL);         /* from the first menu with no game on: out of DOOM */
    else if (p->home || p->back) key(currentMenu->prevMenu ? KEY_BACKSPACE : KEY_ESCAPE);
    else if (on_slider() && p->x >= 0) return;                /* (a finger drags it) */
    else if ((p->pick || p->again) && on_slider()) {          /* up a step, and from its end to its start */
        const int v = slider(-1);
        slider(v >= slider_most() ? 0 : v + 1);
    } else if (!p->pick) return;
    else if (help_ours()) s_read = true, S_StartSound(0, sfx_pistol);
    else key(KEY_ENTER);
}

/* Whether a fight is on: something cried, shot or was hit in the last second, or has the player in its sight.
 * USR2 held on then goes on shooting, and does not ask whether to leave. */
static bool monster(const mobj_t *o)          /* (o may be a wall's or a floor's place: those have no thinker) */
{
    return o && o->thinker.function.acp1 == (actionf_p1)P_MobjThinker && (o->flags & MF_COUNTKILL || o->type == MT_SKULL);
}

static bool rival(const mobj_t *o)            /* ... another marine, each against all */
{
    return s_match && deathmatch && o && o->thinker.function.acp1 == (actionf_p1)P_MobjThinker && o->player && o->player != &players[consoleplayer];
}

static bool fighting(void)
{
    mobj_t *const me = players[consoleplayer].mo;
    if (gamestate != GS_LEVEL || !usergame || demoplayback || !me) return false;
    if (s_fight && gametic - s_fight < (s_match ? 3 : 1) * TICRATE) return true;
    for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
        mobj_t *const o = (mobj_t *)t;
        if ((rival(o) || (monster(o) && o->target == me)) && o->health > 0 && P_CheckSight(o, me)) return true;
    }
    return false;
}

static bool gun_empty(const player_t *pl, int w)              /* not enough for one shot of it */
{
    const ammotype_t a = weaponinfo[w].ammo;
    return a != am_noammo && pl->ammo[a] < (w == wp_bfg ? 40 : w == wp_supershotgun ? 2 : 1);
}

/* Back to the one in the hand: no change after all, but for one that is on its way down already: that has to come up
 * as itself (DOOM would bring up weapon "no change", which there is not). */
static void take_weapon(player_t *pl, int w)
{
    const bool down = pl->psprites[ps_weapon].state == &states[weaponinfo[pl->readyweapon].downstate];
    pl->pendingweapon = w == (int)pl->readyweapon && !down ? wp_nochange : (weapontype_t)w;
}

static bool gun_there(int w)                  /* (a code gives all nine: a game file has no pictures of some) */
{
    return gamemode == shareware ? w != wp_plasma && w != wp_bfg && w != wp_supershotgun : gamemode == commercial || w != wp_supershotgun;
}

static int s_want = -1, s_wantTic;            /* a match: the weapon a swipe asked for, until its tic was run; that tic, -1: not under way yet */

/* A swipe: the next weapon there is, in the order of DOOM's keys, or the one before, and its name. One that is
 * empty too: a swipe always does something, and only a swipe changes it (gun_kept). */
static void change_weapon(int way)
{
    static const byte order[] = { wp_fist, wp_chainsaw, wp_pistol, wp_shotgun, wp_supershotgun, wp_chaingun, wp_missile,
                                  wp_plasma, wp_bfg };
    static char *const name[NUMWEAPONS] = { "fist", "pistol", "shotgun", "chaingun", "rocket launcher", "plasma rifle", "bfg 9000",
                                            "chainsaw", "super shotgun" };
    enum { N = sizeof order };
    player_t *pl = &players[consoleplayer];
    const int now = s_want >= 0 ? s_want : pl->pendingweapon != wp_nochange ? pl->pendingweapon : pl->readyweapon;
    int at = 0;
    while (at < N - 1 && order[at] != now) ++at;
    for (int k = 1; k < N; ++k) {
        const int w = order[(at + (way > 0 ? k : N - k)) % N];
        if (!pl->weaponowned[w] || (w == wp_fist && pl->weaponowned[wp_chainsaw] && !pl->powers[pw_strength])) continue;
        if (!gun_there(w)) continue;
        if (s_match) s_want = w, s_wantTic = -1;
        else take_weapon(pl, w);
        pl->message = name[w];
        return;
    }
}

/* DOOM takes another weapon by itself when the one in the hand is empty (P_CheckAmmo, after the last shot and
 * on a press): the fist, as a rule. Here it stays in the hand. pending, owned: from before the tic. One that
 * was found, and bullets found with the fist up, change it as ever. */
static void gun_kept(player_t *pl, int pending, const doom_boolean owned[NUMWEAPONS])
{
    pspdef_t *g = &pl->psprites[ps_weapon];
    if (gamestate != GS_LEVEL || gameaction != ga_nothing || pl->playerstate != PST_LIVE) return;
    if (pending != wp_nochange || pl->pendingweapon == wp_nochange || !gun_empty(pl, pl->readyweapon)) return;
    if (memcmp(owned, pl->weaponowned, sizeof pl->weaponowned)) return;
    pl->pendingweapon = wp_nochange;
    P_SetPsprite(pl, ps_weapon, (statenum_t)weaponinfo[pl->readyweapon].readystate);
    g->sy = WEAPONTOP;
}

/* A game is on: the player's, or one of the title's own with no menu over it. Those are felt as well, lights, motor
 * and all, as if someone played them: they show what the Recon does with DOOM. */
static bool game_on(void) { return demoplayback ? !menuactive && !messageToPrint : usergame; }

static void feel_in(int fx, int how, doom_rgb_t tint)
{
    if (H->fx && fx) H->fx(H->ctx, fx, how, tint);
}

static void feel(int fx, int how) { feel_in(fx, how, (doom_rgb_t){ 0, 0, 0 }); }

/* The level map: its keys, and where FOLLOW is off the tilt and a finger that move it. */
static int s_zoom, s_zoomAt;                  /* DOOM's key to zoom, down since; 0: neither */

static void map_key(int k, bool down)
{
    event_t e = { down ? ev_keydown : ev_keyup, k, 0, 0 };
    AM_Responder(&e);
}

static void keys_show(bool up)
{
    s_keys = up;
    s_keysAt = s_beat;
    s_key = -1;
    if (!up) s_bar = true;                    /* (the status bar was under them) */
}

static void map_work(doom_pad_t *p)
{
    static const byte k[KEYS] = { 0, 0, AM_GOBIGKEY, AM_FOLLOWKEY, AM_GRIDKEY, AM_MARKKEY, AM_CLEARMARKKEY, 0 };
    static int x, y;                          /* where the finger that moves the map was */
    static bool moves;
    const bool on = s_keys && p->x >= 0, drag = on && !p->key && !p->tap && !followplayer;
    if (on) s_keysAt = s_beat;
    s_key = on && p->key ? (p->y - DOOM_KEYS_Y) / KEY_H * 4 + p->x / KEY_W : -1;
    if (s_key >= KEYS || (on && p->y < DOOM_KEYS_Y)) s_key = -1;

    const int zoom = s_key == K_IN ? AM_ZOOMINKEY : s_key == K_OUT ? AM_ZOOMOUTKEY : 0;
    if (s_zoom && s_zoom != zoom && s_beat - s_zoomAt >= ZOOM_TICS) map_key(s_zoom, false), s_zoom = 0;
    if (zoom && !s_zoom) map_key(s_zoom = zoom, true), s_zoomAt = s_beat;

    if (p->tap && !p->key) keys_show(!s_keys);
    else if (p->tap && s_key == K_CLOSE) keys_show(false);
    else if (p->tap && s_key >= 0 && k[s_key]) {
        map_key(k[s_key], true);
        if (s_key == K_FOLLOW && !followplayer) players[consoleplayer].message = "follow mode off: tilt moves the map";
    }
    if (s_keys && s_beat - s_keysAt >= KEYS_TICS) keys_show(false);

    m_paninc.x = m_paninc.y = 0;
    if (drag && moves) {
        m_paninc.x = -FTOM(p->x - x);
        m_paninc.y = FTOM(p->y - y);
    } else if (!drag && !followplayer) {
        m_paninc.x = FixedMul(FTOM(F_PANINC), p->turn * (FRACUNIT / 256));
        m_paninc.y = FixedMul(FTOM(F_PANINC), p->walk * (FRACUNIT / 256));
    }
    moves = drag;
    x = p->x;
    y = p->y;
    if (!followplayer) p->turn = p->walk = 0;
}

/* What the buttons, the glass and the tilt mean now, as DOOM's keys (menus) or its own command for the tic. True: the
 * game has them, a press of USE with it (press_use). */
static bool steer(void)
{
    static bool dry, maptold;
    doom_pad_t p = { 0 };
    const int at = place();
    player_t *const pl = &players[consoleplayer];
    H->sense = (uint8_t)mouseSensitivity;
    H->pad(H->ctx, at, lit(), &p);
    doom_memset(&emptycmd, 0, sizeof emptycmd);
    s_going = p.going;
    if (p.leave) stop(DOOM_QUIT, NULL);       /* the way out: the game is saved (title: there is none) */
    const char *const asks = p.news && H->news ? H->news(H->ctx) : NULL;
    if (asks) {                               /* what rolls by on the Recon's bar was tapped: leave the game for it? */
        S_StartSound(0, sfx_swtchn);
        M_StartMessage((char *)asks, there, true);
        return false;
    }
    p.any = (uint8_t)(p.any + p.news);        /* (nothing there: a touch like any other) */

    const bool playing = at == DOOM_AT_PLAY || at == DOOM_AT_KEYS, menu = at == DOOM_AT_MENU || at == DOOM_AT_SLIDER || at == DOOM_AT_GRID;
    if (menu || at == DOOM_AT_TITLE) s_middle = true;
    else if (playing && s_middle) {
        s_middle = false;
        H->centre(H->ctx);
        p.walk = p.turn = p.side = 0;         /* (read against the old middle) */
    }
    const int kind = playing ? DOOM_AT_PLAY : menu ? DOOM_AT_MENU : at;
    if (kind != s_was) s_uses = 0, s_finger.on = s_finger.beside = false;
    s_was = kind;
    if (!automapactive) s_keys = false, s_zoom = 0, followplayer = 1;         /* (the next time it is up, as it was the first) */
    else m_paninc.x = m_paninc.y = 0;
    s_dead = at == DOOM_AT_DEAD ? s_dead + 1 : 0;
    if (at != DOOM_AT_ASK) {
        s_asked = NULL;
        s_held = false;
        if (!p.held) memcpy(s_ammo, pl->ammo, sizeof s_ammo);
        else if (p.held >= DOOM_QUIT_MS && !fighting()) {     /* DOOM's own question */
            s_held = playing;
            S_StartSound(0, sfx_swtchn);
            M_QuitDOOM(0);
            return false;
        }
    }

    switch (at) {
    case DOOM_AT_NOWHERE:
        break;
    case DOOM_AT_ASK:
        ask_input(&p);
        return false;
    case DOOM_AT_MENU:
    case DOOM_AT_SLIDER:
    case DOOM_AT_GRID:
        menu_input(&p);
        return false;
    case DOOM_AT_TITLE:
        if (p.home) stop(DOOM_QUIT, NULL);
        else if (p.any) key(KEY_ESCAPE);      /* DOOM's menu */
        return false;
    case DOOM_AT_BETWEEN:
        if (p.menu || p.home || (p.any && gamestate == GS_FINALE && gamemode != commercial && !s_match)) key(KEY_ESCAPE);
        else if (p.any) s_uses = 1;           /* the tally to its end, the next level; a match's story: the first one again */
        break;
    case DOOM_AT_DEAD:
        if (p.menu || p.home) key(KEY_ESCAPE);
        else if (p.any && s_dead > TICRATE) s_uses = 1;         /* the level again, once the fall is over */
        break;
    default:
        if (p.menu || p.home) {
            key(KEY_ESCAPE);
            return false;
        }
        if (automapactive) map_work(&p);
        if (p.map & 1) {
            key(KEY_TAB);
            if (!automapactive && !maptold) maptold = true, pl->message = "tap the map: zoom, grid, marks";
        }
        emptycmd.forwardmove = (char)(p.walk * WALK_MAX / 256);
        emptycmd.sidemove = (char)(p.side * SIDE_MAX / 256);
        emptycmd.angleturn = (short)(-p.turn * TURN_MAX / 256);
        for (int i = p.weapon; i; i += i < 0 ? 1 : -1) change_weapon(p.weapon);
        s_uses = (uint8_t)(s_uses + p.use > 4 ? 4 : s_uses + p.use);
        if (!p.fire) dry = false;
        else if (!gun_empty(pl, pl->readyweapon)) emptycmd.buttons |= BT_ATTACK;
        else if (!dry) {
            dry = true;
            pl->message = "no ammo. swipe for another weapon";
            feel(DOOM_FX_EMPTY, 0);
        }
    }
    return true;
}

static bool press_use(void)                   /* down for a tic, up for one: each press opens once */
{
    const bool now = s_uses && !s_usewas;
    if (now) --s_uses;
    return s_usewas = now;
}

/* ------------------------------------------------------------------ what happens, and what it sounds like */

static struct {                               /* the player as the last tic left it */
    bool live, level;
    int time, hurt, cells, secrets;
    bool cards[NUMCARDS];
    int powers[NUMPOWERS];
    playerstate_t state;
    fixed_t x, y, vx, vy;
    bool ground;                              /* it stands on something: the legs push */
    int still;                                /* tics it cannot walk yet (a teleport) */
} s_me;
static bool s_ticking;                        /* in the game's own tic: not the menus' sounds */
static bool s_leaving;                        /* leave(): what goes on now nobody sees */
static int s_bumped;                          /* tics until the next one is felt */
static fixed_t s_press;                       /* how hard it was against a wall lately */

/* A colour into a lamp's sum (doom_lamp): its hue counts for more the more of one it is. */
static void tally(const byte *c, uint32_t sum[3])
{
    const int hi = c[0] > c[1] ? c[0] > c[2] ? c[0] : c[2] : c[1] > c[2] ? c[1] : c[2];
    const int lo = c[0] < c[1] ? c[0] < c[2] ? c[0] : c[2] : c[1] < c[2] ? c[1] : c[2];
    for (int i = 0; i < 3; ++i) sum[i] += (uint32_t)c[i] * (unsigned)(hi - lo + 6);
}

static void tally_state(int st, uint32_t sum[3])              /* the picture of a thing in that state */
{
    const int s = states[st].sprite, f = (int)(states[st].frame & FF_FRAMEMASK);
    if (st == S_NULL || s >= numsprites || f >= sprites[s].numframes) return;      /* (this game file has not got it) */
    const patch_t *p = W_CacheLumpNum(sprites[s].spriteframes[f].lump[0] + firstspritelump, PU_STATIC);
    const byte *pal = W_CacheLumpName("PLAYPAL", PU_CACHE);
    for (int i = 0; i < SHORT(p->width); ++i)
        for (const byte *b = (const byte *)p + LONG(p->columnofs[i]); b[0] != 0xff; b += b[1] + 4)
            for (int k = 0; k < b[1]; ++k) tally(pal + 3 * b[3 + k], sum);
    Z_ChangeTag((void *)p, PU_CACHE);
}

/* The colour of what something throws, from its own pictures in the game file: in flight, and as it bursts (a
 * rocket in flight is grey). Black: not there. */
static doom_rgb_t shot_colour(mobjtype_t type)
{
    static struct { mobjtype_t type; doom_rgb_t c; } known[12];
    static byte n;
    for (int i = 0; i < n; ++i)
        if (known[i].type == type) return known[i].c;
    uint32_t sum[3] = { 0 };
    if (type != MT_ROCKET) tally_state(mobjinfo[type].spawnstate, sum);
    tally_state(mobjinfo[type].deathstate, sum);
    if (n == sizeof known / sizeof *known) n = 0;
    known[n].type = type;
    return known[n++].c = doom_lamp(sum);
}

static doom_rgb_t s_hue;                      /* what the view is in, as a lamp's colour */
static int s_flying;                          /* something was thrown: to be looked for, so many tics more */

/* A look at the picture as it was just drawn, the gun at its foot left out, twelve times a second. */
static void look_round(void)
{
    static int next;
    uint32_t sum[3] = { 0 };
    if (gametic < next && next - gametic < TICRATE) return;
    next = gametic + 3;
    const int rows = s_kind == P_WHOLE ? SCREENHEIGHT : viewheight * 3 / 4;
    for (int y = 4; y < rows; y += 7)
        for (int x = y * 5 % 11; x < DOOM_W; x += 11) tally(screen_palette + 3 * screens[0][y * SCREENWIDTH + x], sum);
    s_hue = doom_lamp(sum);
}

/* What a sound stands for. o: the thing it comes from (NULL: the player, or no one), d: how far away. */
static int event_of(int id, const mobj_t *o, int d, int *how)
{
    const player_t *pl = &players[consoleplayer];
    const bool own = o && o == pl->mo;
    const bool mine = o && pl->mo && o->x == pl->mo->x && o->y == pl->mo->y;  /* a shot that starts where the player stands */
    *how = d;
    switch (id) {
    case sfx_pistol: return own ? pl->readyweapon == wp_chaingun ? DOOM_FX_CHAINGUN : DOOM_FX_PISTOL : DOOM_FX_ENEMY;
    case sfx_shotgn: return own ? DOOM_FX_SHOTGUN : DOOM_FX_ENEMY;
    case sfx_dshtgn: return DOOM_FX_SUPER;
    case sfx_bfg: return DOOM_FX_CHARGE;
    case sfx_punch: return DOOM_FX_PUNCH;
    case sfx_sawup:
    case sfx_sawful: return DOOM_FX_SAW;
    case sfx_sawhit: return DOOM_FX_SAWHIT;
    case sfx_rlaunc: return mine ? DOOM_FX_ROCKET : DOOM_FX_BALL;
    case sfx_plasma: return mine ? DOOM_FX_PLASMA : DOOM_FX_BALL;
    case sfx_firsht:
    case sfx_skeatk:
    case sfx_manatk:
    case sfx_sklatk:
    case sfx_vilatk: return DOOM_FX_BALL;
    case sfx_firxpl: return DOOM_FX_BURST;
    case sfx_rxplod: return DOOM_FX_BLAST;
    case sfx_barexp: return o && o->type == MT_BARREL ? DOOM_FX_BARREL : DOOM_FX_BLAST;
    case sfx_claw:
    case sfx_sgtatk:
    case sfx_skepch: return DOOM_FX_CLAW;
    case sfx_hoof:
    case sfx_metal:
    case sfx_bspwlk: return DOOM_FX_STEPS;
    case sfx_doropn:
    case sfx_dorcls:
    case sfx_bdopn:
    case sfx_bdcls: return DOOM_FX_DOOR;
    case sfx_pstart:
    case sfx_pstop: return DOOM_FX_LIFT;
    case sfx_stnmov: return DOOM_FX_FLOOR;
    case sfx_swtchn:
    case sfx_swtchx: return DOOM_FX_SWITCH;
    case sfx_telept: return DOOM_FX_TELEPORT;
    case sfx_oof:                             /* a hard landing (P_ZMovement), or a door that wants its key */
        if (!own) return DOOM_FX_LOCKED;
        *how = -o->momz >> FRACBITS;
        return DOOM_FX_LAND;
    case sfx_wpnup: return DOOM_FX_WEAPON;
    case sfx_itemup:
        for (int i = 0; i < NUMCARDS; ++i) {
            if (!pl->cards[i] || s_me.cards[i]) continue;
            s_me.cards[i] = true;
            return DOOM_FX_BLUEKEY + i % 3;   /* (blue, yellow, red: the cards, then the skulls) */
        }
        return DOOM_FX_ITEM;
    case sfx_getpow: {
        static const struct { byte power, fx; } k[] = {
            { pw_invulnerability, DOOM_FX_INVULN }, { pw_invisibility, DOOM_FX_BLUR }, { pw_ironfeet, DOOM_FX_SUIT },
            { pw_allmap, DOOM_FX_MAP }, { pw_infrared, DOOM_FX_GOGGLES },
        };
        if (pl->powers[pw_strength] == 1) return DOOM_FX_BERSERK;             /* (it counts up) */
        for (unsigned i = 0; i < sizeof k / sizeof *k; ++i)
            if (pl->powers[k[i].power] > s_me.powers[k[i].power]) return k[i].fx;
        return DOOM_FX_SPHERE;
    }
    }
    return DOOM_FX_NONE;
}

/* A sound starts d units off, near enough to be heard, however low it is set: what it says has happened. */
static void heard(const mobj_t *o, int id, int d)
{
    const bool thing = o && o->thinker.function.acp1 == (actionf_p1)P_MobjThinker;      /* (not a wall's or a floor's place) */
    int fx = DOOM_FX_NONE, how = 0;
    if (s_ticking && !game_on()) return;
    if (s_ticking && (rival(o) || (o != players[consoleplayer].mo && monster(o)))) s_fight = gametic;
    if (!s_ticking) fx = id == sfx_pstop || id == sfx_stnmov ? DOOM_FX_MOVE : id == sfx_oof ? DOOM_FX_LOCKED : DOOM_FX_PICK;
    else if (gamestate == GS_INTERMISSION) fx = id == sfx_pistol ? DOOM_FX_TICK : DOOM_FX_ROW;
    else if (gamestate == GS_LEVEL) fx = event_of(id, o, d, &how);
    doom_rgb_t tint = { 0, 0, 0 };
    if (fx == DOOM_FX_BALL || fx == DOOM_FX_BURST || fx == DOOM_FX_BLAST)     /* (one that bursts is no missile any more) */
        if (thing && mobjinfo[o->type].flags & MF_MISSILE) tint = shot_colour(o->type);
    if (fx == DOOM_FX_BALL) s_flying = 2 * TICRATE;
    feel_in(fx, how, tint);
}

/* The game's recordings, in one block read as it starts; one that is not in it is read off the card into DOOM's
 * heap when it is needed, and has to stay there while it plays. */
static struct { const byte *at; int n; } s_rec[NUMSFX];
static byte *s_loan[DOOM_SND_FX];             /* a channel's, if its own is one of those */

static int rec_lump(int id)
{
    char name[9] = "ds";
    strncpy(name + 2, (S_sfx[id].link ? S_sfx[id].link : &S_sfx[id])->name, 6);
    return W_CheckNumForName(name);
}

static void hold(bool on) { H->snd_hold(H->ctx, on); }

static void recordings(void)
{
    const int g = W_CheckNumForName("GENMIDI");
    const size_t bank = g < 0 ? 0 : (size_t)W_LumpLength(g);
    size_t want = bank, at = bank;
    if (!H->snd) return;
    for (int i = 1; i < NUMSFX; ++i) {
        const int l = S_sfx[i].link ? -1 : rec_lump(i);
        if (l >= 0 && want + (size_t)W_LumpLength(l) <= H->sounds) want += (size_t)W_LumpLength(l);
    }
    byte *const b = want ? port_try(want) : NULL;
    if (!b) return;                           /* (no music then; the effects each as they come) */
    if (bank) W_ReadLump(g, b);
    for (int i = 1; i < NUMSFX; ++i) {
        const int l = S_sfx[i].link ? -1 : rec_lump(i), n = l < 0 ? 0 : W_LumpLength(l);
        if (!n || at + (size_t)n > want) continue;
        W_ReadLump(l, b + at);
        s_rec[i].at = b + at;
        s_rec[i].n = n;
        at += (size_t)n;
    }
    for (int i = 1; i < NUMSFX; ++i)
        if (S_sfx[i].link) s_rec[i] = s_rec[S_sfx[i].link - S_sfx];
    hold(true);
    doom_snd_init(H->snd, b, (int)bank);
    hold(false);
}

/* DOOM's slip: a switch that goes back says where it keeps its place, not what it is. What lies there for its
 * x and y are zeros, so it is heard at the middle of the map. */
static bool slip(const void *from) { return (const byte *)from >= (const byte *)buttonlist && (const byte *)from < (const byte *)(buttonlist + MAXBUTTONS); }

/* How loud what comes from there is, 0 .. 127, as DOOM 1.9 has it: whole within 200 units, gone at 1200, a level's
 * eighth map never quite. *far: how far that is. -1: not to be heard. */
static int loudness(const void *from, int *far)
{
    enum { WHOLE = 200, GONE = 1200 };
    const mobj_t *me = players[consoleplayer].mo, *o = from;
    const int full = snd_SfxVolume * 8;
    *far = 0;
    if (!o || !me || o == me) return full;
    const int d = P_AproxDistance(me->x - (slip(o) ? 0 : o->x), me->y - (slip(o) ? 0 : o->y)) >> FRACBITS;
    *far = d;
    if (d < WHOLE) return full;
    if (gamemap == 8) return d >= GONE ? 15 : 15 + (full - 15) * (GONE - d) / (GONE - WHOLE);
    return d >= GONE ? -1 : full * (GONE - d) / (GONE - WHOLE);
}

/* The engine starts a sound (S_StartSound): DOOM 1.9's own way through it, eight at a time. */
void doom_s_start(void *from, int id)
{
    int far;
    if (s_leaving || id < 1 || id >= NUMSFX) return;
    const int volume = loudness(from, &far);
    if (volume < 0) return;
    /* (DOOM draws a number for each one's pitch. No sound card of its day heard it, but the next one out of that row
     * is where the marine's face looks) */
    if (id != sfx_itemup && id != sfx_tink && (volume || !from || from == players[consoleplayer].mo)) M_Random();
    if (!slip(from)) heard(from, id, far);
    if (H->snd) H->snd->full = (uint8_t)(snd_SfxVolume * 8);
    if (!H->snd || (!volume && from)) return;
    S_StopSound(from);                        /* one at a time from one place, and from none */
    const int ch = S_getChannel(from, &S_sfx[id]);
    if (ch < 0) return;                       /* all of them matter more */
    const byte *at = s_rec[id].at;
    int n = s_rec[id].n;
    if (!at) {
        const int l = rec_lump(id);
        if (l >= 0) {
            at = s_loan[ch] = W_CacheLumpNum(l, PU_STATIC);
            n = W_LumpLength(l);
        }
    }
    hold(true);
    const bool on = doom_snd_start(H->snd, ch, at, n, volume);
    hold(false);
    if (!on) S_StopChannel(ch);
}

void doom_s_stop(int ch)                      /* S_StopChannel */
{
    channel_t *c = &channels_s_sound[ch];
    if (!c->sfxinfo) return;
    c->sfxinfo = NULL;
    if (H->snd) {
        hold(true);
        doom_snd_stop(H->snd, ch);
        hold(false);
    }
    if (!s_loan[ch]) return;
    const byte *const b = s_loan[ch];
    s_loan[ch] = NULL;
    for (int i = 0; i < DOOM_SND_FX; ++i)
        if (s_loan[i] == b) return;
    Z_ChangeTag((void *)b, PU_CACHE);
}

void doom_s_update(void *me)                  /* S_UpdateSounds: each as loud as where it is now */
{
    int far;
    for (int ch = 0; ch < numChannels; ++ch) {
        const channel_t *c = &channels_s_sound[ch];
        if (!c->sfxinfo) continue;
        const bool away = c->origin && c->origin != me;
        const int v = away ? loudness(c->origin, &far) : 1;
        if (v <= 0 || !H->snd || !doom_snd_on(H->snd, ch)) S_StopChannel(ch);
        else if (away) doom_snd_volume(H->snd, ch, v);
    }
}

void doom_s_song(int num, int looping)        /* S_ChangeMusic */
{
    if (num <= mus_None || num >= NUMMUSIC) return;
    if (num == mus_intro && W_CheckNumForName("D_INTROA") >= 0) num = mus_introa;       /* (the one written for this chip) */
    musicinfo_t *const song = &S_music[num];
    if (song == mus_playing_s_sound) return;
    S_StopMusic();
    char name[9] = "d_";
    strncpy(name + 2, song->name, 6);
    const int l = W_CheckNumForName(name);
    if (!H->snd || l < 0) return;
    song->data = W_CacheLumpNum(l, PU_MUSIC);
    hold(true);
    doom_mus_play(&H->snd->mus, song->data, W_LumpLength(l), looping);
    hold(false);
    mus_playing_s_sound = song;
}

void doom_i_song(int what)                    /* I_StopSong, I_PauseSong, I_ResumeSong */
{
    if (!H->snd) return;
    hold(true);
    if (!what) doom_mus_stop(&H->snd->mus);
    else doom_mus_pause(&H->snd->mus, what > 0);
    hold(false);
}

void doom_i_song_volume(int v)                /* I_SetMusicVolume: the menu's 0 .. 15 (DOOM says 127 first, every time) */
{
    if (!H->snd || v > 15) return;
    hold(true);
    doom_mus_volume(&H->snd->mus, v * 8);
    hold(false);
}

/* Who got him, in a match: in that marine's colour. */
static doom_rgb_t got_by(const player_t *pl)
{
    const player_t *const p = deathmatch && pl->attacker ? pl->attacker->player : NULL;
    return p && p != pl ? doom_marine((int)(p - players)) : (doom_rgb_t){ 0, 0, 0 };
}

/* What the tic did to the player that no sound tells. */
static void happened(void)
{
    const player_t *pl = &players[consoleplayer];
    const mobj_t *me = pl->mo;
    const bool game = game_on(), level = game && gamestate == GS_LEVEL;
    const bool live = level && me && gameaction == ga_nothing;
    if (s_me.level && game && !level) feel(DOOM_FX_DONE, 0);
    s_me.level = level;
    if (live && s_me.live && leveltime == s_me.time + 1) {    /* (not over a menu, a game read from the card) */
        const int hurt = pl->damagecount - (s_me.hurt > 0 ? s_me.hurt - 1 : 0);
        if (hurt > 0) feel(DOOM_FX_HURT, hurt), s_fight = gametic;
        if (pl->playerstate == PST_DEAD && s_me.state == PST_LIVE) feel_in(DOOM_FX_DEATH, 0, got_by(pl));
        if (pl->secretcount > s_me.secrets) feel(DOOM_FX_SECRET, 0);
        if (pl->readyweapon == wp_bfg && pl->ammo[am_cell] <= s_me.cells - 40) feel(DOOM_FX_BFG, 0);
        const pspdef_t *g = &pl->psprites[ps_weapon];
        if (g->state == &states[S_PUNCH2] && g->tics == states[S_PUNCH2].tics) feel(DOOM_FX_FIST, 0);

        /* a wall, a barrel, a monster in the way: it was to go just this far (its speed, and this tic's push).
         * What is missing of that is what stopped it. All at once as it is run into: a bump; from then on what
         * it is pushed with, for as long as it is pushed against, or along it at a slant: it grinds. */
        fixed_t vx = s_me.vx, vy = s_me.vy;
        const bool push = s_me.ground && !s_me.still && pl->playerstate == PST_LIVE && (pl->cmd.forwardmove || pl->cmd.sidemove);
        if (push) {
            const unsigned a = me->angle >> ANGLETOFINESHIFT, b = (me->angle - ANG90) >> ANGLETOFINESHIFT;
            vx += FixedMul(pl->cmd.forwardmove * 2048, finecosine[a]) + FixedMul(pl->cmd.sidemove * 2048, finecosine[b]);
            vy += FixedMul(pl->cmd.forwardmove * 2048, finesine[a]) + FixedMul(pl->cmd.sidemove * 2048, finesine[b]);
        }
        const fixed_t dx = me->x - s_me.x, dy = me->y - s_me.y;
        const bool moved = hurt <= 0 && P_AproxDistance(dx, dy) < 40 * FRACUNIT;      /* (by itself: no hit, no teleport) */
        const fixed_t press = moved ? P_AproxDistance(vx - dx, vy - dy) : 0;
        if (s_bumped) --s_bumped;
        else if (press > s_press + 5 * FRACUNIT / 2 && press > P_AproxDistance(vx, vy) * 3 / 10) {
            feel(DOOM_FX_BUMP, 0);
            s_bumped = 8;
        }
        if (push && press > FRACUNIT * 15 / 100) feel(DOOM_FX_GRIND, press > 4 * FRACUNIT ? 400 : (int)(press * 100 >> FRACBITS));
        s_press = press > s_press ? press : s_press - s_press / 4;
    } else s_press = 0;
    s_me.live = live;
    if (!live) return;
    s_me.ground = me->z <= me->floorz;
    s_me.still = me->reactiontime;
    s_me.time = leveltime;
    s_me.hurt = pl->damagecount;
    s_me.state = pl->playerstate;
    s_me.secrets = pl->secretcount;
    s_me.cells = pl->ammo[am_cell];
    for (int i = 0; i < NUMCARDS; ++i) s_me.cards[i] = pl->cards[i];
    for (int i = 0; i < NUMPOWERS; ++i) s_me.powers[i] = pl->powers[i];
    s_me.x = me->x;
    s_me.y = me->y;
    s_me.vx = me->momx;
    s_me.vy = me->momy;
}

/* The room's own light, from where the player stands in it (it flickers and blinks there as it does in the
 * picture), in the colour of what he sees. */
static doom_rgb_t room_light(void)
{
    const player_t *pl = &players[consoleplayer];
    const bool level = gamestate == GS_LEVEL && pl->mo;
    doom_rgb_t c = doom_room(s_hue, !level || pl->fixedcolormap ? 220 : pl->mo->subsector->sector->lightlevel);
    if (!level || !s_flying) return c;
    /* what was thrown and flies near him, nearest first */
    const mobj_t *one = NULL;
    int near = 700;
    for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
        const mobj_t *o = (const mobj_t *)t;
        if (t->function.acp1 != (actionf_p1)P_MobjThinker || !(o->flags & MF_MISSILE) || o->target == pl->mo) continue;
        const int d = P_AproxDistance(pl->mo->x - o->x, pl->mo->y - o->y) >> FRACBITS;
        if (d < near) near = d, one = o;
    }
    if (!one) {
        --s_flying;
        return c;
    }
    s_flying = TICRATE;
    const doom_rgb_t own = shot_colour(one->type);
    if (own.r | own.g | own.b) c = doom_room_shot(c, own, (700 - near) * 255 / (700 - DOOM_NEAR));
    return c;
}

/* The two lights: the player's health on the back, the room he is in in front; the title and its menus burn, and a
 * match's page is in this player's colour. */
static void lights(void)
{
    static doom_glow_t was[2];
    static bool told;
    doom_glow_t g[2];
    const player_t *pl = &players[consoleplayer];
    const bool game = game_on() && (gamestate == GS_LEVEL || gamestate == GS_INTERMISSION);
    if (!H->glow) return;
    const bool made = !s_match && (s_meet.is == DOOM_MEET_HOLDS || s_meet.is == DOOM_MEET_WITH);       /* (and on until the first tic) */
    const doom_vitals_t l = { !game || made, pl->playerstate == PST_DEAD, pl->health, pl->powers[pw_invulnerability],
                              game ? room_light() : (doom_rgb_t){ 0, 0, 0 }, made ? doom_marine(s_meet.seat) : (doom_rgb_t){ 0, 0, 0 } };
    doom_vitals_glow(&l, g);
    if (told && !memcmp(g, was, sizeof g)) return;
    memcpy(was, g, sizeof g);
    told = true;
    H->glow(H->ctx, g);
}

/* ------------------------------------------------------------------ start, play, leave */

/* The Recon's own saved game. Its name says which game file it belongs to and how this build lays a game
 * out (DOOM saves its things as they are in memory), and a checksum ends it: one that is not all there, or
 * not this build's, is left alone, for DOOM would believe every byte of it. */
static void own_name(char t[SAVESTRINGSIZE])
{
    static const char hex[] = "0123456789abcdef";
    const uint32_t v = H->wad_id ^ (uint32_t)(sizeof(mobj_t) * 1000003u + sizeof(player_t) * 8191u + NUMSTATES);
    memset(t, 0, SAVESTRINGSIZE);
    memcpy(t, "recon ", 6);
    for (int i = 0; i < 8; ++i) t[6 + i] = hex[v >> (28 - 4 * i) & 15];
}

static bool own_there(void)
{
    char want[SAVESTRINGSIZE];
    byte *b = screens[1];                     /* free until the game draws */
    uint32_t h = SUM0, end = 0;
    void *f = H->open(H->ctx, OWN_SAVE, false);
    if (!f) return false;
    int n = H->size(H->ctx, f) - 4;
    bool ok = n > SAVESTRINGSIZE + VERSIONSIZE;
    for (bool first = true; ok && n > 0; first = false) {
        const int k = n < 32768 ? n : 32768;
        ok = H->read(H->ctx, f, b, k) == k;
        if (first) {
            own_name(want);
            ok = ok && !memcmp(b, want, sizeof want) && !memcmp(b + SAVESTRINGSIZE, "version 110", 12);
            s_last.e = gamemode == commercial ? 0 : b[SAVESTRINGSIZE + VERSIONSIZE + 1];       /* (after how hard it is) */
            s_last.m = b[SAVESTRINGSIZE + VERSIONSIZE + 2];
        }
        h = sum(h, b, k);
        n -= k;
    }
    ok = ok && H->read(H->ctx, f, &end, 4) == 4 && end == h;
    H->close(H->ctx, f);
    return ok;
}

/* What OPTIONS sets, kept from one opening to the next. */
static int *const s_set[] = { &showMessages, &detailLevel, &screenblocks, &mouseSensitivity, &snd_SfxVolume, &snd_MusicVolume, &s_bright };
static const int8_t s_setmax[] = { 1, 1, 11, 9, 15, 15, BRIGHTS - 1 };
enum { SETS = sizeof s_set / sizeof *s_set };
static byte s_setwas[SETS];

static void own_settings(void)
{
    byte b[4 + SETS];
    void *f = H->open(H->ctx, OWN_SET, false);
    if (f) {
        const int n = H->read(H->ctx, f, b, sizeof b) - 4;    /* (one from before there was a brightness has one less) */
        const bool ok = (n == SETS && !memcmp(b, "DRS5", 4)) || (n == SETS - 1 && !memcmp(b, "DRS4", 4));
        H->close(H->ctx, f);
        for (int i = 0; ok && i < n; ++i)
            if (b[4 + i] <= s_setmax[i]) *s_set[i] = b[4 + i];
    }
    for (int i = 0; i < SETS; ++i) s_setwas[i] = (byte)*s_set[i];
    if (s_bright >= 0) bright(s_bright);
}

static void own_settings_save(void)
{
    byte b[4 + SETS] = "DRS5";
    for (int i = 0; i < SETS; ++i) b[4 + i] = (byte)*s_set[i];
    if (!memcmp(b + 4, s_setwas, SETS)) return;
    void *f = H->open(H->ctx, OWN_SET, true);
    if (!f) return;
    H->write(H->ctx, f, b, sizeof b);
    H->close(H->ctx, f);
}

/* A game that was left, and another one is about to take its place: it goes to the first of LOAD GAME's six that is
 * empty, under its level's name. Not one that had hardly begun (an episode's first level), nor with none empty. */
static bool keep_last(void)
{
    char name[] = "doomsav0.dsg";
    byte *const b = screens[1];               /* ... and the two after it: free, but for a melt */
    void *f;
    if (!s_last.there || s_last.ours || s_last.m < 2) return false;
    while ((f = H->open(H->ctx, name, false))) {
        H->close(H->ctx, f);
        if (++name[7] == '0' + load_end) return false;
    }
    if (!(f = H->open(H->ctx, OWN_SAVE, false))) return false;
    const int n = H->size(H->ctx, f) - 4;     /* (our checksum is not DOOM's) */
    const bool ok = n > SAVESTRINGSIZE && n <= SCREENS - SCREENWIDTH * SCREENHEIGHT && H->read(H->ctx, f, b, n) == n;
    H->close(H->ctx, f);
    if (!ok || !(f = H->open(H->ctx, name, true))) return false;
    memset(b, 0, SAVESTRINGSIZE);
    strncpy((char *)b, s_last.e ? mapnames[(s_last.e - 1) * 9 + s_last.m - 1] : mapnames2[s_last.m - 1], SAVESTRINGSIZE - 1);
    H->write(H->ctx, f, b, n);
    return H->close(H->ctx, f);
}

/* The game as it stands, to the Recon's own file. False: it is not safe on the card, the one before is. */
static bool own_save(void)
{
    const bool kept = keep_last();
    jmp_buf here, *const was = s_out;
    s_written = false;
    if (!setjmp(here)) {
        s_out = &here;
        own_name(savedescription);
        savegameslot = OWN_SLOT;
        G_DoSaveGame();
    } else {                                  /* DOOM gave up over it: a level too big for its buffer */
        s_why = DOOM_LEFT;
        H->why[0] = 0;
        if (s_wfile) H->close(H->ctx, s_wfile);
        s_wfile = NULL;
        s_written = false;
    }
    s_out = was;
    if (s_written) {
        s_last.there = s_last.ours = true;
        s_last.e = gamemode == commercial ? 0 : (byte)gameepisode;
        s_last.m = (byte)gamemap;
    }
    players[consoleplayer].message = kept ? "your last game is in load game" : NULL;       /* (not "game saved.") */
    return s_written;
}

static bool s_began;                          /* a level has begun: it is to be saved */

static void level_save(void)
{
    s_began = false;
    if (!usergame || demoplayback || gamestate != GS_LEVEL || players[consoleplayer].playerstate != PST_LIVE) return;
    own_save();
}

static void tell(void)                        /* the host, where the game is */
{
    H->state = menuactive || messageToPrint ? DOOM_ST_MENU
             : gamestate == GS_DEMOSCREEN || demoplayback ? DOOM_ST_TITLE
             : gamestate == GS_LEVEL ? DOOM_ST_PLAY : DOOM_ST_BETWEEN;
    H->playing = usergame && !demoplayback;
}

/* D_DoomMain, for a game file that has been looked through and no command line. */
static void start(void)
{
    static char *args[] = { "doom", NULL };
    static const GameMode_t mode[] = { shareware, shareware, registered, retail, commercial };
    s_starting = true;
    H->state = DOOM_ST_LOADING;

    doom_print = port_print;
    doom_malloc = port_malloc;
    doom_free = port_free;
    doom_open = port_open;
    doom_close = port_close;
    doom_read = port_read;
    doom_write = port_write;
    doom_seek = port_seek;
    doom_tell = port_tell;
    doom_eof = port_eof;
    doom_gettime = port_time;
    doom_exit = port_exit;
    doom_getenv = port_getenv;
    doom_flags = DOOM_FLAG_HIDE_MOUSE_OPTIONS;
    myargc = 1;
    myargv = args;

    gamemode = mode[H->game <= 4 ? H->game : 0];
    startskill = sk_medium;
    startepisode = startmap = 1;
    D_AddFile(WAD_NAME);

    /* four screens in one block; the first is I_InitGraphics's later, so its place is the Recon's picture.
     * A saved game is put together in the last three, and DOOM lets one be 4.6 KB longer than they are. */
    s_big = SCREENS;
    V_Init();
    M_LoadDefaults();
    screenblocks = 10;
    own_settings();
    if (screenblocks < 10) screenblocks = 10;
    mb_used = 1;
    s_big = H->zone &= ~(size_t)4095;
    Z_Init();                                 /* (it thinks in whole megabytes) */
    mainzone->size = (int)H->zone;
    mainzone->blocklist.next->size = (int)(H->zone - sizeof(memzone_t)) - 128;    /* (a wall's column is read up to 127 bytes past its end) */
    W_InitMultipleFiles(wadfiles);
    s_pic = screens[0];
    I_InitGraphics();
    s_page = port_try(PIC * sizeof *s_page);

    /* something of the game's own to look at while the rest loads */
    s_last.there = own_there();
    I_SetPalette(W_CacheLumpName("PLAYPAL", PU_CACHE));
    V_DrawPatch(0, 0, 0, W_CacheLumpName("TITLEPIC", PU_CACHE));
    s_kind = P_WHOLE;
    emit();

    M_Init();
    own_menus();

    /* R_Init */
    static char *const whole[4] = { "PNAMES", "TEXTURE1", "TEXTURE2", "COLORMAP" };
    for (int i = 0; i < 4; ++i) {
        const int l = W_CheckNumForName(whole[i]);
        s_whole[i] = l < 0 ? ~0u : (uint32_t)lumpinfo[l].position;
    }
    Z_FreeTags(PU_CACHE, PU_CACHE);
    s_heads = true;
    R_InitData();
    s_heads = false;
    Z_FreeTags(PU_CACHE, PU_CACHE);           /* the pictures read in part */
    R_InitPointToAngle();
    R_InitTables();
    R_SetViewSize(screenblocks, detailLevel);
    R_InitPlanes();
    R_InitLightTables();
    R_InitSkyMap();
    R_InitTranslationTables();
    framecount = 0;

    P_Init();
    D_CheckNetGame();
    finit_height = VIEW_H & ~1;               /* the map's rows: an even number, for DOOM's dot in the middle of it */
    for (int i = 15; i < NUM_QUITMESSAGES; ++i) endmsg[i] = endmsg[1 + i % 14];    /* (crude ones no DOOM shipped) */
    recordings();
    numChannels = DOOM_SND_FX;
    S_Init(snd_SfxVolume, snd_MusicVolume);
    HU_Init();
    ST_Init();

    D_StartTitle();                           /* DOOM's title, its menu up: a new game, or one that was saved */
    M_StartControlPanel();
    if (s_last.there) itemOn = loadgame;
    H->saved = s_last.there;
    s_starting = false;
}

/* A thing goes (P_RemoveMobj). DOOM leaves its address with whoever was after it, or was hurt by it: a soul that
 * burnt out, a barrel, a marine's old body. What lies there next is read as that thing, another thing on each Recon of a
 * match, and an address out of it may be anywhere. Not while the title's games run: those are DOOM's to the tic. */
void doom_p_remove(void *thing)
{
    mobj_t *const gone = thing;
    if ((gone->flags & MF_SPECIAL) && !(gone->flags & MF_DROPPED) && gone->type != MT_INV && gone->type != MT_INS) {
        itemrespawnque[iquehead] = gone->spawnpoint;
        itemrespawntime[iquehead] = leveltime;
        iquehead = (iquehead + 1) & (ITEMQUESIZE - 1);
        if (iquehead == iquetail) iquetail = (iquetail + 1) & (ITEMQUESIZE - 1);
    }
    if (!demoplayback && ((gone->flags & MF_COUNTKILL) || gone->type == MT_SKULL || gone->type == MT_BARREL || gone->type == MT_PLAYER)) {
        for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
            mobj_t *const o = (mobj_t *)t;
            if (t->function.acp1 != (actionf_p1)P_MobjThinker) continue;
            if (o->target == gone) o->target = NULL;
            if (o->tracer == gone) o->tracer = NULL;
        }
        for (int i = 0; i < MAXPLAYERS; ++i)
            if (players[i].attacker == gone) players[i].attacker = NULL;
        for (int i = 0; i < numsectors; ++i)
            if (sectors[i].soundtarget == gone) sectors[i].soundtarget = NULL;
    }
    P_UnsetThingPosition(gone);
    S_StopSound(gone);
    P_RemoveThinker(&gone->thinker);
}

/* May a player come (back) into the game at this start (G_CheckSpot)? If so his old body stays behind, and a light goes up
 * 20 ahead of him, with its sound. DOOM takes that place out of its sines with an angle that is below nought for half
 * the ways a start can face, so from what lies before the table. In the DOS game its tangents do: whoever comes back
 * facing west has no light and no sound, for they are far outside the level. On the board something else does, or
 * nothing at all, and the run ends there; and in a match every Recon has to have that light at the same place, whatever
 * its build. So: the DOS game's places, each from the table it is in. */
static fixed_t sine_from(int i) { return i < 0 ? finetangent[FINEANGLES / 2 + i] : finesine[i]; }

int doom_g_spot(int seat, void *start)
{
    const mapthing_t *const at = start;
    player_t *const p = &players[seat];
    const unsigned x = (unsigned)at->x << FRACBITS, y = (unsigned)at->y << FRACBITS;
    if (!p->mo) {                             /* the level begins: nobody below him may stand there */
        for (int i = 0; i < seat; ++i)
            if (players[i].mo->x == (fixed_t)x && players[i].mo->y == (fixed_t)y) return false;
        return true;
    }
    if (!P_CheckPosition(p->mo, (fixed_t)x, (fixed_t)y)) return false;
    if (bodyqueslot >= BODYQUESIZE) P_RemoveMobj(bodyque[bodyqueslot % BODYQUESIZE]);
    bodyque[bodyqueslot++ % BODYQUESIZE] = p->mo;
    const int way = at->angle / 45 & 7, an = (way < 4 ? way : way - 8) * (FINEANGLES / 8);
    mobj_t *const light = P_SpawnMobj((fixed_t)(x + 20u * (unsigned)sine_from(an + FINEANGLES / 4)), (fixed_t)(y + 20u * (unsigned)sine_from(an)),
                                      R_PointInSubsector((fixed_t)x, (fixed_t)y)->sector->floorheight, MT_TFOG);
    if (players[consoleplayer].viewz != 1) S_StartSound(light, sfx_telept);       /* (not as a level begins) */
    return true;
}

/* A thing a monster was after is not in the save, and DOOM leaves its old address in the thing's place. */
static void mend_load(void)
{
    for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next)
        if (t->function.acp1 == (actionf_p1)P_MobjThinker) ((mobj_t *)t)->tracer = NULL;
}

/* PureDOOM brings the gun to the middle of the view as it fires, DOOM leaves it where the walk had it. Not
 * only a matter of looks: the next change of weapon starts from there and takes a tic more or less for it,
 * and the title's games, which are nothing but the keys someone pressed, then go wrong half way: the marine
 * runs into walls and dies. So it goes back to where it was. */
typedef struct { pspdef_t gun; int pending; doom_boolean owned[NUMWEAPONS]; } arms_t;        /* a player's, from before the tic */

static bool gun_moving(const player_t *p, const pspdef_t *g)
{
    const weaponinfo_t *w = &weaponinfo[p->readyweapon];
    return !g->state || g->state == &states[w->upstate] || g->state == &states[w->downstate];
}

static void arms_were(arms_t *a, const player_t *pl)
{
    a->gun = pl->psprites[ps_weapon];
    if (gamestate != GS_LEVEL || gameaction != ga_nothing || gun_moving(pl, &a->gun)) a->gun.state = NULL;
    a->pending = pl->pendingweapon;
    memcpy(a->owned, pl->weaponowned, sizeof a->owned);
}

static void gun_back(player_t *p, const pspdef_t *was)
{
    pspdef_t *g = &p->psprites[ps_weapon];
    if (gamestate != GS_LEVEL || g->sx != FRACUNIT || g->sy != WEAPONTOP || !was->state) return;
    if (gun_moving(p, g) || g->state == &states[weaponinfo[p->readyweapon].readystate]) return;
    g->sx = was->sx;
    g->sy = was->sy;
}

/* Nightmare's demons and shots are twice as fast. DOOM halves its own tables for that as such a game begins, and puts
 * them back as another does, but not right around a saved game: one loaded after nightmare leaves them fast, and with
 * the next nightmare they are halved to nothing, and the first demon to wake hangs the game; a nightmare one that was
 * saved is loaded with slow ones. */
static void speeds(bool fast)
{
    static const struct { short thing; byte slow, fast; } k[] = { { MT_BRUISERSHOT, 15, 20 }, { MT_HEADSHOT, 10, 20 }, { MT_TROOPSHOT, 10, 20 } };
    for (int i = S_SARG_RUN1; i <= S_SARG_PAIN2; ++i) states[i].tics = (i >= S_SARG_ATK1 && i <= S_SARG_ATK3 ? 8 : 2) / (fast ? 2 : 1);
    for (unsigned i = 0; i < sizeof k / sizeof *k; ++i) mobjinfo[k[i].thing].speed = (fast ? k[i].fast : k[i].slow) * FRACUNIT;
}

static void tic_ran(void)                     /* ... what comes after each one */
{
    happened();
    lights();
    if (H->says) {
        for (int i = 1; i < NUMSFX; ++i)
            if (!strcmp(S_sfx[i].name, H->say)) doom_s_start(NULL, i);
        H->says = false;
    }
    gametic++;
    S_UpdateSounds(players[consoleplayer].mo);
    H->tics++;
    if (!(gametic & 63)) {
        const uint32_t f = (uint32_t)Z_FreeMemory();
        if (!H->zone_low || f < H->zone_low) H->zone_low = f;
    }
}

/* ------------------------------------------------------------------ a match */

/* DOOM between two to four Recons (doom_net.h): what that file decides, when a tic may run and with which moves, done
 * to the engine. The same things happen in the same tics on all of them, so whatever here touches the game goes by the
 * moves, the seats and the rules alone, never by what is only this Recon's: whose eyes it looks through, its menus, its
 * settings, its hands. Those have the moves, and what is drawn, heard and felt. */
#ifndef DOOM_WATCH
#define DOOM_WATCH(after)                     /* (the host tests look at the game here, before and after each tic) */
#endif
#define MELT_MS   1300                        /* DOOM's melt, 45 tics on these rows: nobody can move until it is over on all of them */

static doom_rules_t s_rules;
static mobj_t s_nobody;                       /* the marine of a seat that nobody has: out of everyone's way */
static bool s_anew;                           /* the story was read: the episode from its start */
static bool s_shot;                           /* fired since the last move */
static bool s_called;                         /* it began from the page, which is up until the first tic */
static uint32_t s_handAt, s_drawnAt, s_meltAt;

static const char *marine(int i)
{
    static const char *const k[DOOM_SEATS] = { "green", "indigo", "brown", "red" };
    return k[i];
}

/* What it has to say, over the game, as DOOM shows another player's words: at once, and for their four seconds nothing
 * that is picked up takes their place. What is not about him (his: it is) does not push away what is. */
static void news(bool his, const char *a, const char *b, const char *c)
{
    static bool was;
    char t[40];
    if (!his && was && message_nottobefuckedwith) return;
    was = his;
    strcpy(t, a);
    strcat(t, b);
    strcat(t, c);
    HUlib_addMessageToSText(&w_message, 0, t);
    message_on = message_nottobefuckedwith = true;
    message_counter = HU_MSGTIMEOUT;
}

static const char *missing(void)
{
    static char t[24];
    uint32_t ms = 0;
    const int i = s_match ? doom_net_waits(&s_net, &ms, H->ms(H->ctx)) : -1;
    if (i < 0 || i == s_net.me || ms < 300 || !s_net.run) return NULL;
    strcpy(t, "waiting for ");
    strcat(t, marine(i));
    return t;
}

static angle_t turned(void)
{
    const player_t *const pl = &players[consoleplayer];
    const doom_seat_t *const me = &s_net.seat[s_net.me];
    int32_t sum = 0;
    if (!s_match || !s_net.run || gamestate != GS_LEVEL || pl->playerstate != PST_LIVE || pl->mo->reactiontime) return 0;
    for (int32_t t = s_net.run; t < me->got; ++t) sum += me->mv[t % DOOM_NET_RING].turn;
    return (angle_t)sum << 16;
}

/* ---- its moves, and the air */

static uint8_t s_packet[DOOM_NET_MOST];

static void net_out(void)
{
    const int n = doom_net_out(&s_net, s_packet, H->ms(H->ctx));
    if (n) H->send(H->ctx, s_packet, n);
}

static void net_work(void)                    /* what came, for the match and for its page; what is to go */
{
    for (int n, k = 0; k < 32 && (n = H->recv(H->ctx, s_packet, sizeof s_packet)) != 0; ++k) {
        if (n < 0) {
            s_strange = H->ms(H->ctx) ? H->ms(H->ctx) : 1;
            continue;
        }
        doom_meet_in(&s_meet, s_packet, n, H->ms(H->ctx));
        if (s_net.state) doom_net_in(&s_net, s_packet, n, H->ms(H->ctx));
    }
    if (s_net.state) {
        doom_net_tick(&s_net, H->ms(H->ctx));
        net_out();
    }
    if (!s_meet.is) return;
    doom_meet_tick(&s_meet, H->ms(H->ctx));
    const int n = doom_meet_out(&s_meet, s_packet, H->ms(H->ctx));
    if (n) H->send(H->ctx, s_packet, n);
}

/* The player's next move: as his hands are (steer), or he stands. */
static void make_move(bool his)
{
    doom_move_t m = { 0, 0, 0, 0 };
    if (his) {
        m.ahead = emptycmd.forwardmove;
        m.side = emptycmd.sidemove;
        m.turn = emptycmd.angleturn;
        m.buttons = (uint8_t)((emptycmd.buttons & BT_ATTACK) | (s_shot ? BT_ATTACK : 0) | (press_use() ? BT_USE : 0));
        if (s_want >= 0 && s_wantTic < 0) {
            m.buttons |= (uint8_t)(BT_CHANGE | s_want << BT_WEAPONSHIFT);
            s_wantTic = s_net.seat[s_net.me].got;
        }
    }
    s_shot = false;
    doom_net_make(&s_net, &m);
}

/* A look at the hands: DOOM's menus at once, the marine's part with his next move. */
static void hand(void)
{
    s_handAt = H->ms(H->ctx);
    steer();
    s_shot |= emptycmd.buttons & BT_ATTACK;
    D_ProcessEvents();
    eventhead = eventtail = 0;
    M_Ticker();
    s_beat++;
}

/* The engine looks at its network a few times in each picture it draws: so do we, for the moves are due by the clock,
 * not by the pictures. */
void doom_net_update(void)
{
    if (!s_match) return;
    net_work();
    if (!doom_net_makes(&s_net)) return;
    while (doom_net_makes(&s_net)) make_move(!s_melt);
    net_out();
}

/* ---- the game, all of it the same on each Recon */

/* Whether two games are the same one: every thing in it, every player, the doors and lifts, the row of chance. */
static uint32_t game_sum(void)
{
    uint32_t h = SUM0;
#define IN(v) h = ((h << 5 | h >> 27) ^ (uint32_t)(v)) * 0x9e3779b1u
    IN(gamestate << 16 | gameepisode << 8 | gamemap);
    IN(prndindex);
    IN(gameaction);
    for (int i = 0; i < DOOM_SEATS; ++i) {
        const player_t *const p = &players[i];
        if (!playeringame[i]) continue;
        IN(i << 8 | p->playerstate);
        IN(p->health << 16 | p->armorpoints << 2 | p->armortype);
        IN(p->readyweapon << 8 | p->pendingweapon);
        for (int k = 0; k < NUMAMMO; ++k) IN(p->ammo[k]);
        for (int k = 0; k < NUMWEAPONS; ++k) IN(p->weaponowned[k]);
        for (int k = 0; k < NUMPOWERS; ++k) IN(p->powers[k]);
        for (int k = 0; k < DOOM_SEATS; ++k) IN(p->frags[k]);
        for (int k = 0; k < NUMPSPRITES; ++k) {
            const pspdef_t *const g = &p->psprites[k];
            IN(g->state ? g->state - states : -1);
            IN(g->tics);
            IN(g->sx ^ g->sy << 1);
        }
    }
    if (gamestate != GS_LEVEL) return h;
    IN(leveltime);
    for (const thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
        const mobj_t *const o = (const mobj_t *)t;
        if (t->function.acp1 != (actionf_p1)P_MobjThinker) continue;
        IN(o->x);
        IN(o->y);
        IN(o->z);
        IN(o->angle);
        IN(o->momx);
        IN(o->momy);
        IN(o->momz);
        IN(o->flags);
        IN(o->type << 16 ^ o->health);
        IN((o->state - states) << 16 ^ o->tics);
        IN(o->movedir << 24 ^ o->movecount << 16 ^ o->threshold << 8 ^ o->reactiontime);
    }
    for (int i = 0; i < numsectors; ++i) IN(sectors[i].floorheight ^ sectors[i].ceilingheight << 1 ^ sectors[i].lightlevel << 8 ^ sectors[i].special);
#undef IN
    return h;
}

static int level_no(void) { return gameepisode * 40 + gamemap; }      /* ... as the order to begin it again has it */

/* A level from its start, every player new in it. */
static void match_level(int episode, int map)
{
    speeds(false);
    gameskill = sk_medium;                    /* (G_InitNew speeds them up if it is to be nightmare) */
    for (int i = 0; i < DOOM_SEATS; ++i)
        if (!playeringame[i]) players[i].mo = &s_nobody;      /* (DOOM looks where the lower seats' marines stand) */
    G_InitNew((skill_t)s_rules.skill, episode, map);
}

static void match_first(unsigned plays)       /* the first tic: whatever was on here goes */
{
    M_ClearMenus();
    messageToPrint = 0;
    advancedemo = false;
    s_began = s_anew = false;
    s_fight = 0;
    gametic = maketic = 0;                    /* (a homing rocket goes by it) */
    doom_memset(players, 0, sizeof players);
    doom_memset(netcmds, 0, sizeof netcmds);
    doom_memset(consistancy, 0, sizeof consistancy);
    s_nobody.x = s_nobody.y = s_nobody.z = -32768 * FRACUNIT;
    for (int i = 0; i < DOOM_SEATS; ++i) playeringame[i] = plays >> i & 1;
    consoleplayer = displayplayer = s_net.me;
    char back[] = "STFB0";                    /* his colour behind his face, in the status bar */
    back[4] = (char)('0' + s_net.me);
    faceback = W_CacheLumpName(back, PU_STATIC);
    netgame = true;
    netdemo = respawnparm = fastparm = false;
    nomonsters = !s_rules.monsters;
    deathmatch = s_rules.kind == DOOM_ALTDEATH ? 2 : s_rules.kind == DOOM_DEATHMATCH;
    match_level(s_rules.episode, s_rules.map);
}

static void seat_gone(int i)                  /* ... from this tic on: his marine falls where he stands */
{
    player_t *const p = &players[i];
    if (!playeringame[i]) return;
    if (gamestate == GS_LEVEL && p->mo && p->mo != &s_nobody) {
        if (p->mo->health > 0) {
            p->mo->health = p->health = 0;    /* (or the body would go on picking things up) */
            P_KillMobj(NULL, p->mo);
        }
        p->mo->player = NULL;
    }
    p->mo = &s_nobody;
    doom_memset(&p->cmd, 0, sizeof p->cmd);
    playeringame[i] = false;
    news(true, marine(i), " left the game", "");
}

/* Who fell to whom, in this player's words. */
static void who_fell(bool fresh)
{
    static int was[DOOM_SEATS][DOOM_SEATS];
    const int me = consoleplayer;
    for (int k = 0; k < DOOM_SEATS; ++k)
        for (int v = 0; v < DOOM_SEATS; ++v) {
            const bool one = players[k].frags[v] == was[k][v] + 1;
            was[k][v] = players[k].frags[v];
            if (!one || fresh || k == v || !deathmatch || !playeringame[v]) continue;
            if (k == me) news(true, "you fragged ", marine(v), ""), feel_in(DOOM_FX_FRAG, 0, doom_marine(v));
            else news(v == me, marine(k), " fragged ", v == me ? "you" : marine(v));
        }
}

static int within_of(int v, int most) { return v > most ? most : v < -most ? -most : v; }

/* One tic, with everyone's moves. True: a level has begun with it, or the tally, or the story. */
static bool match_tic(const doom_turn_t *t)
{
    const gamestate_t was = gamestate;
    const bool first = !s_net.run;
    arms_t arms[DOOM_SEATS];
    if (!first) DOOM_WATCH(false);
    if (first) match_first(t->plays);
    else if (t->again) {
        match_level(t->level / 40, t->level % 40);
        for (int i = 0; i < DOOM_SEATS * DOOM_SEATS; ++i) players[i / DOOM_SEATS].frags[i % DOOM_SEATS] = s_net.againScore[i / DOOM_SEATS][i % DOOM_SEATS];
    } else if (s_anew) match_level(s_rules.episode, 1);
    s_anew = false;
    for (int i = 0; i < DOOM_SEATS; ++i)
        if (t->goes >> i & 1) seat_gone(i);

    for (int i = 0; i < DOOM_SEATS; ++i) {
        const doom_move_t *const m = &t->mv[i];
        ticcmd_t *const c = &netcmds[i][gametic % BACKUPTICS];
        if (!playeringame[i]) continue;
        doom_memset(c, 0, sizeof *c);
        c->forwardmove = (char)within_of(m->ahead, WALK_MAX);
        c->sidemove = (char)within_of(m->side, SIDE_MAX);
        c->angleturn = m->turn;
        c->buttons = m->buttons & (BT_ATTACK | BT_USE);
        c->consistancy = consistancy[i][gametic % BACKUPTICS];      /* (DOOM's own check of that, which we do not use) */
        if ((m->buttons & BT_CHANGE) && gamestate == GS_LEVEL && players[i].playerstate == PST_LIVE) {     /* a swipe, as change_weapon has it */
            const int w = m->buttons >> BT_WEAPONSHIFT & 15;
            if (w < NUMWEAPONS && players[i].weaponowned[w] && gun_there(w)) take_weapon(&players[i], w);
        }
        if (gun_empty(&players[i], players[i].readyweapon)) c->buttons &= (byte)~BT_ATTACK;      /* (pressed before he could see that it is: as in steer) */
        arms_were(&arms[i], &players[i]);
    }
    s_ticking = true;
    G_Ticker();
    s_ticking = false;
    for (int i = 0; i < DOOM_SEATS; ++i) {
        if (!playeringame[i]) continue;
        gun_kept(&players[i], arms[i].pending, arms[i].owned);
        gun_back(&players[i], &arms[i].gun);
    }
    const bool begins = gamestate == GS_LEVEL && leveltime == 1;
    if (begins && s_rules.minutes) levelTimer = true, levelTimeCount = s_rules.minutes * 60 * TICRATE;
    if (gamestate == GS_FINALE && gamemode != commercial && finalecount > 5 * TICRATE)        /* (DOOM leaves it at that) */
        for (int i = 0; i < DOOM_SEATS; ++i) s_anew |= (t->plays >> i & 1) && (t->mv[i].buttons & (BT_ATTACK | BT_USE));
    who_fell(begins);
    if (s_want >= 0 && s_wantTic >= 0 && gametic >= s_wantTic) s_want = -1;
    tic_ran();
    maketic = gametic;
    DOOM_WATCH(true);

    doom_net_ran(&s_net, H->ms(H->ctx));
    if (doom_net_sums(&s_net)) {
        int16_t score[DOOM_SEATS][DOOM_SEATS];
        for (int i = 0; i < DOOM_SEATS * DOOM_SEATS; ++i) score[i / DOOM_SEATS][i % DOOM_SEATS] = (int16_t)players[i / DOOM_SEATS].frags[i % DOOM_SEATS];
        doom_net_sum(&s_net, game_sum(), level_no(), score);
    }
    return begins || gamestate != was;
}

/* ---- in, on and out */

/* It begins on this Recon: which of them it is, how many they are, what is played. The level comes with the first tic,
 * which needs a move of everyone's. */
static void match_begin(unsigned number, int me, int seats, const doom_rules_t *rules)
{
    if (usergame && !demoplayback && gamestate == GS_LEVEL && gameaction == ga_nothing && players[consoleplayer].playerstate == PST_LIVE) own_save();
    s_rules = *rules;
    s_match = true;
    s_want = -1;
    s_uses = 0;
    s_handAt = s_drawnAt = s_meltAt = H->ms(H->ctx);
    doom_net_begin(&s_net, (uint16_t)number, me, seats, 3, H->ms(H->ctx));
}

/* This player is out of it: back to the title. The others still get his last moves, and that he has left (byes). */
static void match_end(void)
{
    if (!s_match) return;
    s_match = s_called = false;
    doom_net_bye(&s_net, H->ms(H->ctx));
    netgame = netdemo = nomonsters = levelTimer = false;
    deathmatch = 0;
    for (int i = 0; i < DOOM_SEATS; ++i) playeringame[i] = !i;
    consoleplayer = displayplayer = 0;
    s_want = -1;
    if (automapactive) AM_Stop();
    M_ClearMenus();
    messageToPrint = 0;
    D_StartTitle();
    D_DoAdvanceDemo();
}

static void match_leave(int ch)
{
    if (ch == 'y') match_end();
}

static void byes(void)                        /* ... until they all know, or a second and a half is gone */
{
    if (s_net.state && s_net.state != DOOM_NET_PLAYS && doom_net_over(&s_net, H->ms(H->ctx))) s_net.state = DOOM_NET_OFF;
}

static void calls(void)                       /* START is said until all of them play; one who leaves says it along with his byes */
{
    bool all = true;
    if (!s_meet.calls || s_meet.begins) return;          /* (begins: not even here yet) */
    for (int i = 0; i < DOOM_SEATS; ++i) all = all && (i == s_net.me || s_net.seat[i].spoke || s_net.seat[i].is != DOOM_NET_IN);
    if (all || !s_net.state) doom_meet_done(&s_meet);
}

/* The radio, each time round, and the page where a match is made. */
static void air_pass(void)
{
    static int there;                         /* how many were on the page */
    const bool up = lobby_up() && !s_match;
    if (!H->air) return;
    if (!up && s_meet.is && !s_meet.calls) doom_meet_close(&s_meet);
    if (!s_match && !up && !s_meet.is && !s_net.state) {
        if (s_airs) H->air(H->ctx, false), s_airs = DOOM_AIR_OFF;
        return;
    }
    s_airs = H->air(H->ctx, true);
    if (s_match) return;                      /* (match_pass does the rest) */
    if (up && s_airs != DOOM_AIR_ON) s_meet.is = DOOM_MEET_OFF;
    else if (up && (!s_meet.is || s_meet.is == DOOM_MEET_BYE)) {
        const doom_who_t me = { H->id, (uint16_t)H->dice(H->ctx) };
        doom_meet_open(&s_meet, s_kindOf, H->wad_id, me, H->name, &s_plays[s_kindOf], H->ms(H->ctx));
        there = 1;
    }
    net_work();
    calls();
    byes();
    if (up && s_meet.is && s_meet.n != there) S_StartSound(0, s_meet.n > there ? sfx_telept : sfx_swtchx), there = s_meet.n;
    if (!doom_meet_begins(&s_meet)) return;
    s_plays[s_kindOf] = s_meet.rules;
    s_called = true;
    match_begin(s_meet.match, s_meet.seat, s_meet.n, &s_meet.rules);
}

static void air_tells(void)                   /* the host's console */
{
    H->match.is = s_match ? 2 : s_meet.is && s_meet.is != DOOM_MEET_BYE ? 1 : 0;
    H->match.players = (uint8_t)(s_match ? doom_net_players(&s_net) : s_meet.n);
    H->match.seat = s_match ? s_net.me : s_meet.seat;
    H->match.delay = s_net.delay;
    H->match.in = s_net.in;
    H->match.out = s_net.sentN;
    H->match.stands = s_net.stalls;
    H->match.longest = s_net.stallMost;
    H->match.drifts = s_net.drifts;
}

static void match_pass(bool away)             /* away: the host has the screen and the hands for something else */
{
    const uint32_t a = now_us();
    uint32_t now = H->ms(H->ctx);
    bool made = false, ran = false;
    doom_turn_t t;
    spent(-1);
    net_work();
    calls();
    if (s_called && !s_net.run && !lobby_up()) {      /* (he left its page, before anything had begun) */
        match_end();
        return;
    }
    if (s_net.state != DOOM_NET_PLAYS) {
        match_end();
        M_StartMessage("the game went on without you.\n\n" PRESSKEY, 0, false);
        return;
    }
    if (s_melt) {                             /* (by the clock, as the tics are) */
        const uint32_t ms = now - s_meltAt;
        const int n = ms >= 1000 ? TICRATE : (int)ms * TICRATE / 1000;
        doom_pad_t none;
        if (place() != DOOM_AT_ASK && !menuactive) H->pad(H->ctx, DOOM_AT_NOWHERE, 0, &none);        /* (pressed for nothing) */
        if (n > 0) melt(n), s_meltAt = now;
        ran = true;
    }
    const bool his = !away && !s_melt;
    while (doom_net_makes(&s_net)) {
        if (his) hand();
        if (!s_match) return;                 /* (left by the menu) */
        make_move(his);
        made = true;
    }
    if (his && now - s_handAt >= 1000 / TICRATE) hand();      /* (the match stands still: its menus do not) */
    if (!s_match) return;
    if (made) net_out();

    for (int k = 0; k < 2 * DOOM_NET_LAG && doom_net_next(&s_net, &t); ++k) {
        ran = true;
        s_melt = false;
        if (!match_tic(&t)) continue;
        doom_net_hold(&s_net, MELT_MS, H->ms(H->ctx));
        break;
    }
    const uint32_t b = now_us();
    spent(DOOM_T_TICS);
    now = H->ms(H->ctx);
    if (!away && (ran || now - s_drawnAt >= (made || menuactive || messageToPrint ? 1000 / TICRATE : 100))) {
        const bool melts = s_melt;
        draw();
        if (s_melt && !melts) s_meltAt = H->ms(H->ctx);
        s_drawnAt = now;
        const uint32_t c = now_us();
        if (b - a > H->tic_us) H->tic_us = b - a;
        if (c - b > H->draw_us) H->draw_us = c - b;
    }
    tell();
    H->nap(H->ctx, away ? 5 : 1);
}

static void tic(void)
{
    arms_t arms;
    if (steer() && press_use()) emptycmd.buttons |= BT_USE;
    D_ProcessEvents();
    eventhead = eventtail = 0;                /* only the queue's first few places have memory (doom_window.ld) */
    G_BuildTiccmd(&netcmds[consoleplayer][maketic % BACKUPTICS]);
    if (menuactive && demosequence >= 0) {    /* the title's round waits: its next game, read off the card, would stop the menu */
        if (gamestate == GS_DEMOSCREEN && pagetic < 2 * TICRATE) pagetic = 2 * TICRATE;
    } else if (advancedemo) {
        if (gameaction == ga_newgame || gameaction == ga_loadgame) advancedemo = false;      /* (picked there: that comes now) */
        else D_DoAdvanceDemo();
    }
    M_Ticker();
    const bool loading = gameaction == ga_loadgame;               /* (picked in this tic's menu, too) */
    player_t *const pl = &players[consoleplayer];
    arms_were(&arms, pl);
    if (gameaction == ga_newgame || gameaction == ga_playdemo) speeds(false), gameskill = sk_medium;      /* (G_InitNew speeds them up) */
    s_ticking = true;
    G_Ticker();
    s_ticking = false;
    if (usergame && !demoplayback && !loading) gun_kept(pl, arms.pending, arms.owned);
    gun_back(pl, &arms.gun);
    if (loading && gameaction == ga_nothing) mend_load(), speeds(gameskill == sk_nightmare);
    if (usergame && !demoplayback && gamestate == GS_LEVEL && leveltime == 1) s_began = true;
    tic_ran();
    maketic++;
    s_beat++;
}

static void play(void)
{
    uint32_t t0 = H->ms(H->ctx), done = 0;
    for (;;) {
        const int want = H->want(H->ctx);
        if (want == DOOM_LEAVE) return;
        air_pass();
        air_tells();
        if (s_match) {
            match_pass(want == DOOM_HOLD);
            t0 = H->ms(H->ctx), done = 0;
            continue;
        }
        const uint32_t now = H->ms(H->ctx);
        uint32_t due = (now - t0) * TICRATE / 1000;
        if (want == DOOM_HOLD || due <= done) {
            if (want == DOOM_HOLD) t0 = now, done = 0;
            H->nap(H->ctx, want == DOOM_HOLD ? 20 : 2);
            continue;
        }
        uint32_t n = due - done;
        if (n > 4) n = 4;                     /* behind: the time lost stays lost */
        done = due;
        while (done >= TICRATE) done -= TICRATE, t0 += 1000;

        const uint32_t a = now_us();
        spent(-1);
        if (s_melt) {
            doom_pad_t none;
            if (place() != DOOM_AT_ASK && !menuactive)        /* what is pressed meanwhile is for nothing, but in a menu */
                H->pad(H->ctx, DOOM_AT_NOWHERE, 0, &none);
            melt((int)n);
        } else
            while (n-- && !s_melt) {
                const gamestate_t was = gamestate;
                tic();
                if (gamestate != was || wipegamestate != gamestate) break;   /* a new picture: it melts in */
            }
        const uint32_t b = now_us();
        spent(DOOM_T_TICS);
        draw();
        const uint32_t c = now_us();
        if (b - a > H->tic_us) H->tic_us = b - a;
        if (c - b > H->draw_us) H->draw_us = c - b;
        tell();
        if (s_began && !s_melt) level_save(); /* (the melt's pictures are where it puts a game together) */
        H->nap(H->ctx, 1);                    /* the core's idle task too */
    }
}

static void last_moves(void)                  /* the others get to know that he is gone: from the match, from its page */
{
    if (s_net.state) doom_net_bye(&s_net, H->ms(H->ctx));
    if (!s_meet.calls) doom_meet_close(&s_meet);
    while (s_net.state || s_meet.is) {
        net_work();
        calls();
        byes();
        H->nap(H->ctx, 4);
    }
    s_net.state = DOOM_NET_OFF;
}

/* The way out: the game as it stands, saved. Dead, or between two levels, DOOM has nothing it can save: the
 * level started again, or the next one, is. With no game on (the title, one that was ended, a story told to its
 * end) the last one saved stays what it is. */
static void leave(void)
{
    s_leaving = true;
    H->saved = s_last.there;
    if (s_net.state || s_meet.is) last_moves();
    if (s_starting || (gameaction == ga_loadgame && !s_match)) return;       /* nothing has begun */
    own_settings_save();
    if (s_match) return;
    doom_memset(&emptycmd, 0, sizeof emptycmd);
    for (int i = 0; i < 4; ++i) {
        if (!usergame || demoplayback) break;
        if (gamestate == GS_LEVEL && gameaction == ga_nothing && players[consoleplayer].playerstate == PST_LIVE) break;
        menuactive = false;
        paused = false;
        if (gameaction == ga_nothing) {
            if (gamestate == GS_LEVEL) players[consoleplayer].playerstate = PST_REBORN;
            else if (gamestate == GS_INTERMISSION) WI_End(), G_WorldDone();
            else if (gamestate == GS_FINALE && gamemode == commercial && gamemap != 30) gameaction = ga_worlddone;
            else break;
        }
        doom_memset(&netcmds[consoleplayer][gametic % BACKUPTICS], 0, sizeof(ticcmd_t));
        G_Ticker();
        gametic++;
        maketic++;
    }
    if (!usergame || demoplayback || gamestate != GS_LEVEL || players[consoleplayer].playerstate != PST_LIVE) return;
    H->save_failed = !own_save();
    H->saved = s_last.there;
}

/* DOOM's last word, the sound it quits with: it is heard out while the game is saved, and after that for as long as
 * DOOM itself waited for it, a second and a half in all. A press is enough of it. */
static void last_word(void)
{
    doom_pad_t p;
    bool on = s_bye && H->snd;
    H->pad(H->ctx, DOOM_AT_BETWEEN, 0, &p);   /* (what was pressed up to here is for nothing) */
    while (on && (int32_t)(now_us() - s_bye) < 1500000 && H->want(H->ctx) == DOOM_GO) {
        on = false;
        for (int ch = 0; ch < DOOM_SND_FX; ++ch) on |= doom_snd_on(H->snd, ch);
        H->nap(H->ctx, 20);
        H->pad(H->ctx, DOOM_AT_BETWEEN, 0, &p);
        if (p.any || p.menu || p.home) break;
    }
}

int doom_port_run(doom_host_t *h)
{
    jmp_buf out;
    H = h;
    s_out = &out;
    h->why[0] = 0;
    h->card_failed = h->no_memory = h->saved = h->save_failed = false;
    s_why = DOOM_LEFT;
    if (!setjmp(out)) {
        start();
        play();
    }
    if (s_why == DOOM_FAILED) {
        if ((s_net.state || s_meet.is) && !setjmp(out)) last_moves();
        s_why = DOOM_FAILED;
    } else {
        const int why = s_why;
        if (!setjmp(out)) leave();
        else h->save_failed = true;           /* DOOM gave up over it */
        s_why = why;
        h->why[0] = 0;
        if (why == DOOM_QUIT && s_bye) last_word();
    }
    if (h->air) h->air(h->ctx, false);
    if (h->snd) {                             /* what it plays from goes now */
        hold(true);
        doom_snd_drop(h->snd);
        hold(false);
    }
    free_all();
    return s_why;
}

/* ------------------------------------------------------------------ the game file */

static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* (on any task: it touches no variable of this file's) */
int doom_wad_check(doom_host_t *h, void *buf, size_t cap, char *name, size_t namelen)
{
    static const char need[][9] = { "PLAYPAL", "COLORMAP", "TITLEPIC", "TEXTURE1", "PNAMES", "S_START", "F_START", "STBAR" };
    enum { NEED = sizeof need / sizeof *need };
    uint8_t *b = buf;
    uint32_t have = 0, id = 2166136261u;
    bool e1 = false, e3 = false, e4 = false, m1 = false;
    h->game = 0;
    h->wad_id = 0;
    if (namelen) name[0] = 0;
    if (h->wad_size < 12) return DOOM_WAD_SHORT;
    if (!h->wad_read(h->ctx, 0, b, 12)) return DOOM_WAD_READ;
    if (!memcmp(b, "PWAD", 4)) return DOOM_WAD_ADDON;
    if (memcmp(b, "IWAD", 4)) return DOOM_WAD_NOT;
    const uint32_t n = rd32(b + 4), at = rd32(b + 8);
    if (!n || n > 65535) return DOOM_WAD_NOT;
    if (at > h->wad_size || n * 16 > h->wad_size - at) return DOOM_WAD_SHORT;
    cap -= cap % 16;
    for (uint32_t i = 0; i < n;) {
        uint32_t k = n - i;
        if (k > cap / 16) k = (uint32_t)(cap / 16);
        if (!h->wad_read(h->ctx, at + i * 16, b, k * 16)) return DOOM_WAD_READ;
        for (uint32_t j = 0; j < k * 16; ++j) id = (id ^ b[j]) * 16777619u;
        for (uint32_t j = 0; j < k; ++j) {
            const uint8_t *e = b + j * 16;
            const uint32_t pos = rd32(e), len = rd32(e + 4);
            char t[9] = { 0 };
            memcpy(t, e + 8, 8);
            if (len && (pos > h->wad_size || len > h->wad_size - pos)) return DOOM_WAD_SHORT;
            for (int q = 0; q < NEED; ++q)
                if (!strcmp(t, need[q])) have |= 1u << q;
            if (!strcmp(t, "E1M1")) e1 = true;
            else if (!strcmp(t, "E3M1")) e3 = true;
            else if (!strcmp(t, "E4M1")) e4 = true;
            else if (!strcmp(t, "MAP01")) m1 = true;
        }
        i += k;
    }
    if (have != (1u << NEED) - 1 || !(e1 || m1)) return DOOM_WAD_NOT;
    h->game = m1 ? 4 : e4 ? 3 : e3 ? 2 : 1;
    h->wad_id = id ^ h->wad_size;
    if (namelen) {
        static const char *const k[] = { "", "DOOM SHAREWARE", "DOOM", "THE ULTIMATE DOOM", "DOOM II" };
        strncpy(name, k[h->game], namelen - 1);
        name[namelen - 1] = 0;
    }
    return DOOM_WAD_OK;
}

#endif /* RB_DOOM */
