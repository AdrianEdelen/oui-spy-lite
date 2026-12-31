/**
 * quake_port.c - quake_port.h: the run itself. The clock, the hands, the picture on its way to the glass, the way in and
 * the way out.
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE

#define Q2_PLAT_ITSELF
#include "quake_int.h"
#include "q2/qcommon/q_perf.h"
#include <math.h>

doom_host_t *H;

static struct {
    jmp_buf out;
    int why, leave;                     /* leave: 0 stays */
    uint8_t pal[768];                   /* the engine's, as it is now */
    int light;                          /* ... lit this much (OPTIONS' brightness) */
    float room[3];                      /* the light where he is, as the one in front has it, */
    uint32_t roomAt;                    /* ... since then */
    bool asks;                          /* "keep holding" is on the glass */
    uint8_t lit[768];
    uint16_t lut[256];
    int tint[4];                        /* hurt, under water: a colour, 0 .. 255, and how much of it */
    bool tinted;                        /* lut is lit and tint */
    bool fresh;                         /* ... and lut still to be made of it */
    quake_is_t is;
    bool early;                         /* pressed before there was a title: its menu is wanted */
    bool middle;                        /* play goes on: as it is held then is the middle */
} Q;

static const int PAK_SIZE = 49951322;   /* the demo's pak0.pak */

int quake_file_check(doom_host_t *h, char *name, size_t namelen) {      /* (no statics here: they are not mapped yet) */
    uint8_t b[12];
    if (namelen) snprintf(name, namelen, "pak0.pak");
    if (h->wad_size < 12) return DOOM_WAD_SHORT;
    if (!h->wad_read(h->ctx, 0, b, 12)) return DOOM_WAD_READ;
    if (memcmp(b, "PACK", 4)) return DOOM_WAD_NOT;
    if (h->wad_size < (uint32_t)PAK_SIZE) return DOOM_WAD_SHORT;
    if (h->wad_size > (uint32_t)PAK_SIZE) return DOOM_WAD_ADDON;            /* the full game's: its levels do not fit the slot */
    if (namelen) snprintf(name, namelen, "QUAKE II DEMO");
    return DOOM_WAD_OK;
}

uint32_t quake_us(void) { return H->us ? H->us(H->ctx) : H->ms(H->ctx) * 1000u; }
static uint32_t s_since;
static void spent(int on) {
    const uint32_t t = quake_us();
    if (on >= 0) H->spent[on] += t - s_since;
    s_since = t;
}

void quake_stop(int why, const char *words) {
    if (words) {
        snprintf(H->why, sizeof H->why, "%s", words);
        for (char *p = H->why; *p; p++) if (*p == '\n') *p = ' ';
    }
    Q.why = why;
    longjmp(Q.out, 1);
}

/* ------------------------------------------------------------------ the stopwatch (q2/qcommon/q_perf.h) */

static struct { uint64_t us[PERF_N], all[PERF_N], worst; uint32_t since, shown; uint8_t in[16]; int depth; } P;

#ifdef __XTENSA__                                       /* (asked some hundred times a picture) */
#define CLOCKS 240
static inline uint32_t clock_(void) { uint32_t t; __asm__ volatile("rsr.ccount %0" : "=a"(t)); return t; }
#else
#define CLOCKS 1
#define clock_ quake_us
#endif

void Perf_Push(int slot) {
    const uint32_t t = clock_();
    P.us[P.in[P.depth & 15]] += t - P.since;
    P.since = t;
    P.in[++P.depth & 15] = (uint8_t)slot;
}

void Perf_Pop(void) {
    const uint32_t t = clock_();
    P.us[P.in[P.depth & 15]] += t - P.since;
    P.since = t;
    if (P.depth) P.depth--;
}

static size_t say_parts(char *to, size_t cap, const uint64_t us[PERF_N], float n) {
    static const char *const name[PERF_N] = { "rest", "server", "game", "client", "view", "world", "edges", "walls", "spans", "models",
                                              "tris", "parts", "hud", "out", "sound", "load" };
    size_t at = 0;
    for (int i = 0; i < PERF_N && at < cap; i++)
        if (us[i] / n >= 0.05f) at += (size_t)snprintf(to + at, cap - at, "%s%s %.1f", at ? ", " : "", name[i], (double)(us[i] / n));
    return at;
}

static void parts(void) {                               /* once a frame, outside of all of them */
    uint64_t sum = 0;
    for (int i = 0; i < PERF_N; i++) sum += P.us[i], P.all[i] += P.us[i];
    if (!H->worst[0]) P.worst = 0;                      /* (it has been read) */
    if (sum > P.worst) P.worst = sum, say_parts(H->worst, sizeof H->worst, P.us, 1000 * CLOCKS);
    memset(P.us, 0, sizeof P.us);
    P.depth = 0, P.in[0] = PERF_REST;
    if (H->frames - P.shown < 32) return;
    say_parts(H->parts, sizeof H->parts, P.all, (float)(H->frames - P.shown) * 1000 * CLOCKS);
    memset(P.all, 0, sizeof P.all);
    P.shown = H->frames;
}

/* ------------------------------------------------------------------ the picture */

static uint16_t swapped(int r, int g, int b) {
    const uint16_t c = (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
    return (uint16_t)(c << 8 | c >> 8);
}

void quake_palette(const uint8_t *p) {
    for (int i = 0; i < 256; i++) memcpy(Q.pal + 3 * i, p + 4 * i, 3);
    Q.fresh = true;
}

/* Lighter for a small screen by day, as Wolfenstein is (lib/wolf/wolf_port.c light()): every colour goes up a soft curve by
 * its light alone, and is no further from grey for it. Black stays black; but the three blacks its ramps of brown, green and
 * grey end in go up with them, or what is in shadow is full of holes. Step 0: as a PC had it. */
static void lit(void) {
    static const float bend[Q2_LIGHTS] = { 1, 0.72f, 0.50f, 0.34f, 0.29f, 0.25f, 0.22f };
    int step = quake_light();
    if (step < 0) step = 0;
    if (step >= Q2_LIGHTS) step = Q2_LIGHTS - 1;
    if (!Q.fresh && step == Q.light) return;
    Q.fresh = false;
    Q.tinted = false;
    Q.light = step;
    for (int i = 0; i < 256; i++) {
        int c[3] = { Q.pal[3 * i], Q.pal[3 * i + 1], Q.pal[3 * i + 2] };
        if (step) {
            const bool end = i && !(c[0] | c[1] | c[2]);          /* the last step of a ramp into the dark, not the black of a slot */
            const float y = end ? 2.2f / 255 : (77 * c[0] + 150 * c[1] + 29 * c[2]) / 65280.0f, up = powf(y, bend[step]);
            if (end) c[0] = c[1] = c[2] = 2;
            for (int j = 0; j < 3; j++) {
                const float v = 255 * up + (c[j] - 255 * y) * (1 + 0.1f * step);
                c[j] = v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5f);
            }
        }
        for (int j = 0; j < 3; j++) Q.lit[3 * i + j] = (uint8_t)c[j];
    }
}

void quake_tint(const float c[4]) {
    int t[4];
    for (int i = 0; i < 4; i++) t[i] = (int)(c[i] * 255) < 0 ? 0 : (int)(c[i] * 255) > 255 ? 255 : (int)(c[i] * 255);
    if (!memcmp(t, Q.tint, sizeof t)) return;
    memcpy(Q.tint, t, sizeof t);
    Q.tinted = false;
}

static void palette(void) {
    lit();
    if (Q.tinted) return;
    Q.tinted = true;
    for (int i = 0; i < 256; i++) {
        int c[3];
        for (int j = 0; j < 3; j++) c[j] = Q.lit[3 * i + j] + (Q.tint[j] - Q.lit[3 * i + j]) * Q.tint[3] / 255;
        Q.lut[i] = swapped(c[0], c[1], c[2]);
    }
}

/* The light of the place he is in, for the one in front: the hue of what he sees, the lamps and what is of one colour
 * before the grey of the walls; how light it is there, by how light the picture is; and what lies over all of it, the
 * red of a hit, the water's, a power's. A moment behind, as the eye is, so that it glides from room to room. */
static void look_round(const uint8_t *pix) {
    uint32_t hue[3] = { 0, 0, 0 }, luma = 0, n = 0;
    for (int y = 3; y < Q2_H - 24; y += 6) for (int x = (y & 4) * 2; x < Q2_W; x += 8, n++) {
        const uint8_t *c = Q.lit + 3 * pix[y * Q2_W + x], *const p = Q.pal + 3 * pix[y * Q2_W + x];
        const int hi = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : c[1] > c[2] ? c[1] : c[2];
        const int lo = c[0] < c[1] ? (c[0] < c[2] ? c[0] : c[2]) : c[1] < c[2] ? c[1] : c[2];
        const uint32_t w = 8 + (uint32_t)(hi - lo) * (uint32_t)(hi - lo) / 64;
        for (int k = 0; k < 3; k++) hue[k] += c[k] * w / 4;
        luma += (77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8;
    }
    const float light = (float)luma / n / 70;           /* (a well lit room of its levels is about 50 to 70) */
    /* its hue as a lamp has it: grey stone stays nearly white, the more of one colour the place is, the purer */
    float top = 1, low = 1e9f, f[3];
    for (int k = 0; k < 3; k++) { if (hue[k] > top) top = hue[k]; if (hue[k] < low) low = hue[k]; }
    const float pure = (top - low) / top, less = low * (0.45f + 0.5f * (pure * 2 > 1 ? 1 : pure * 2));
    for (int k = 0; k < 3; k++) f[k] = (hue[k] - less) / (top - less);
    const doom_rgb_t h = { (uint8_t)(255 * f[0]), (uint8_t)(255 * f[1]), (uint8_t)(255 * f[2]) }, r = doom_room(h, 60 + (int)(195 * (light > 1 ? 1 : light)));
    const float over = Q.tint[3] / 255.0f > 0.6f ? 1 : Q.tint[3] / 255.0f / 0.6f, to[3] = { r.r, r.g, r.b };
    const uint32_t now = H->ms(H->ctx);
    float by = (now - Q.roomAt) / 180.0f;
    if (by > 1 || !Q.roomAt) by = 1;
    Q.roomAt = now ? now : 1;
    for (int k = 0; k < 3; k++) Q.room[k] += (to[k] + (Q.tint[k] * 0.65f - to[k]) * over - Q.room[k]) * by;
}

/* The two lights: his health on the back, in front the room he is in, in the demo of
 * the title as well; with nothing on they burn. */
static void lights(void) {
    static doom_glow_t was[2];
    static bool told;
    static const doom_rgb_t none = { 0, 0, 0 };
    doom_glow_t g[2];
    if (!H->glow) return;
    const int seat = quake_match_seat();
    const bool demo = !Q.is.own && seat < 0 && Q.is.health > 0 && (Q.is.is == Q2_IS_TITLE || Q.is.is == Q2_IS_MENU);
    const bool level = demo || Q.is.is == Q2_IS_PLAY || Q.is.is == Q2_IS_DEAD || Q.is.is == Q2_IS_BETWEEN || (Q.is.is == Q2_IS_MENU && Q.is.own);
    const doom_vitals_t l = { !level, level && Q.is.health <= 0, Q.is.health, level && Q.is.invuln ? 70 : 0,
                              level ? (doom_rgb_t){ (uint8_t)(Q.room[0] + 0.5f), (uint8_t)(Q.room[1] + 0.5f), (uint8_t)(Q.room[2] + 0.5f) } : none, !level && seat >= 0 ? doom_marine(seat) : none };
    doom_vitals_glow(&l, g);
    if (told && !memcmp(g, was, sizeof g)) return;
    memcpy(was, g, sizeof g);
    told = true;
    H->glow(H->ctx, g);
}

typedef struct { const uint8_t *pix; uint16_t lut[256]; } out_t;

static void out_rows(void *arg) {                      /* in the panel's colours, if they are not there already */
    const out_t *const o = arg;
    uint32_t rows[(Q2_H + 31) / 32] = { 0 };
    uint16_t line[Q2_W];
    bool any = false;
    for (int y = 0; y < Q2_H; y++) {
        const uint8_t *s = o->pix + y * Q2_W;
        for (int x = 0; x < Q2_W; x++) line[x] = o->lut[s[x]];
        uint16_t *to = H->out + y * Q2_W;
        if (!memcmp(to, line, sizeof line)) continue;
        memcpy(to, line, sizeof line);
        rows[y >> 5] |= 1u << (y & 31);
        any = true;
    }
    if (any) H->show(H->ctx, rows);
}

bool quake_frame_out(const uint8_t *pix) {
    static out_t o;
    spent(DOOM_T_VIEW);
    Perf_Push(PERF_OUT);
    QG_Settle();
    const bool go = H->turn(H->ctx);
    spent(DOOM_T_WAIT);
    if (!go) { Perf_Pop(); return false; }
    palette();
    look_round(pix);
    memcpy(o.lut, Q.lut, sizeof o.lut);
    o.pix = pix;
    const bool reads = QG_Aside(out_rows, &o);          /* (the next picture begins meanwhile) */
    H->frames++;
    Perf_Pop();
    spent(DOOM_T_ROWS);
    return reads;
}

/* ------------------------------------------------------------------ the hands */

enum { KEY_ESCAPE = 27 };

void quake_leave(int why) { Q.leave = why; }

static void out(int why) {                              /* for good: his game first */
    if (why == DOOM_QUIT || why == DOOM_LEFT || why == DOOM_THERE) quake_keep();
    quake_stop(why, NULL);
}

static void hands(void) {
    doom_pad_t p;
    const bool menu = Q.is.is == Q2_IS_MENU;
    const int at = menu ? quake_menu_place() : Q.is.is == Q2_IS_PLAY ? DOOM_AT_PLAY : Q.is.is == Q2_IS_DEAD ? DOOM_AT_DEAD
                 : Q.is.is == Q2_IS_BETWEEN ? DOOM_AT_BETWEEN : Q.is.is == Q2_IS_TITLE ? DOOM_AT_TITLE : DOOM_AT_NOWHERE;
    memset(&p, 0, sizeof p);
    p.x = p.y = -1;
    H->pad(H->ctx, at, menu ? quake_menu_lit() : 0, &p);
    if (__atomic_load_n(&H->lined, __ATOMIC_ACQUIRE)) {
        quake_do(H->line);
        __atomic_store_n(&H->lined, false, __ATOMIC_RELEASE);
    }
    if (p.leave) out(DOOM_QUIT);
    const char *const asks = p.news && H->news && at != DOOM_AT_NOWHERE && at != DOOM_AT_ASK ? H->news(H->ctx) : NULL;
    if (asks) { quake_ask(asks, "there"); return; }
    if (at != DOOM_AT_PLAY) Q.middle = true;
    else if (Q.middle) {
        Q.middle = false;
        H->centre(H->ctx);
        p.walk = p.turn = p.side = 0;
    }
    quake_going(p.going);
    if (menu) quake_menu(&p);
    else if (p.held >= DOOM_QUIT_MS && at != DOOM_AT_NOWHERE && !(at == DOOM_AT_PLAY && quake_feel_fights())) { quake_do("menu_quit"); p.fire = false; }
    else if (at == DOOM_AT_TITLE) {
        if (p.home) out(DOOM_QUIT);
        if (p.any || p.news || Q.early) quake_key(KEY_ESCAPE);
        Q.early = false;
    } else if ((p.menu || p.home) && at != DOOM_AT_NOWHERE) quake_key(KEY_ESCAPE);     /* (a swipe down: USR1 held is a crouch in play) */
    if (at == DOOM_AT_NOWHERE && p.any && !Q.is.own) Q.early = true;
    quake_hands(&p, at);
}

static void play(void) {
    uint32_t t0 = H->ms(H->ctx);
    for (;;) {
        const int want = H->want(H->ctx);
        if (want == DOOM_LEAVE) out(DOOM_LEFT);
        if (want == DOOM_HOLD) { H->nap(H->ctx, 20); t0 = H->ms(H->ctx); continue; }
        uint32_t ms = H->ms(H->ctx) - t0;
        if (ms < 12) { H->nap(H->ctx, 12 - ms); ms = H->ms(H->ctx) - t0; }
        t0 += ms;
        if (ms > 200) ms = 200;                         /* (so long was the card or the radio busy: that time is not the game's) */
        const uint32_t a = quake_us();
        spent(-1);
        hands();
        quake_match_air();
        quake_frame((int)ms);
        parts();
        const uint32_t b = quake_us();
        if (b - a > H->draw_us) H->draw_us = b - a;
        H->tics++;
        {
            extern int Q_Arena_Total(void), Q_Arena_Peak(void);
            H->zone_low = (uint32_t)(Q_Arena_Total() - Q_Arena_Peak());
        }
        if (b - a > 700000) {                           /* it loaded: what the hands did meanwhile was not for what is on now */
            doom_pad_t p;
            H->pad(H->ctx, DOOM_AT_NOWHERE, 0, &p);
        }
        if (Q.leave) out(Q.leave);
        quake_look(&Q.is);
        quake_feel_frame();
        lights();
        H->playing = Q.is.own && Q.is.is != Q2_IS_TITLE;
        H->state = Q.is.is == Q2_IS_MENU ? DOOM_ST_MENU : Q.is.is == Q2_IS_TITLE ? DOOM_ST_TITLE : Q.is.is == Q2_IS_BETWEEN ? DOOM_ST_BETWEEN
                 : Q.is.is == Q2_IS_LOADING ? DOOM_ST_LOADING : DOOM_ST_PLAY;
        H->nap(H->ctx, 1);
    }
}

/* ------------------------------------------------------------------ in and out */

static void laying(int done, int of) { H->laid = (uint16_t)done, H->lays = (uint16_t)of; H->nap(H->ctx, 1); }

int quake_port_run(doom_host_t *h) {
    void *volatile arena = NULL, *volatile more = NULL;        /* (volatile: set after the setjmp it is read behind) */
    H = h;
    memset(&Q, 0, sizeof Q);
    memset(&P, 0, sizeof P);
    h->parts[0] = h->worst[0] = 0;
    h->why[0] = 0;
    h->card_failed = h->no_memory = h->saved = h->save_failed = false;
    h->state = DOOM_ST_LOADING;
    Q.why = DOOM_LEFT;
    Q.middle = true;
    Q.is.is = Q2_IS_LOADING;
    if (!setjmp(Q.out)) {
        if (!quake_files_open()) quake_stop(DOOM_FAILED, "pak0.pak could not be read");
        const int r = quake_shelf_open(laying);
        if (r != DOOM_LEFT) quake_stop(r, h->why[0] ? NULL : "the flash would not take the game");
        quake_pack_open(laying);
        if (h->want(h->ctx) == DOOM_LEAVE) quake_stop(DOOM_LEFT, NULL);
        h->lays = 0;
        const size_t want = h->zone;
        arena = h->mem(h->ctx, h->zone);                /* (as much of it as there is in one piece: zone) */
        size_t rest = want - h->zone;
        while (arena && rest >= 128 * 1024 && !(more = h->mem(h->ctx, rest))) rest -= 64 * 1024;       /* ... and the rest in another */
        if (!arena || h->zone + (more ? rest : 0) < Q2_LEAST) { h->no_memory = true; quake_stop(DOOM_FAILED, "out of memory"); }
        const size_t first = h->zone;
        if (more) h->zone += rest;
        quake_begin(arena, (int)first, more, more ? (int)rest : 0);
        play();
    }
    QG_Settle();
    if (arena && Q.why != DOOM_FAILED) { if (!setjmp(Q.out)) quake_end(); }
    QG_Settle();
    quake_snd_halt();
    quake_pack_close();
    if (h->air) h->air(h->ctx, false);
    quake_files_close();
    quake_shelf_close();
    if (arena) h->mem_free(h->ctx, arena);
    if (more) h->mem_free(h->ctx, more);
    return Q.why;
}

#endif
