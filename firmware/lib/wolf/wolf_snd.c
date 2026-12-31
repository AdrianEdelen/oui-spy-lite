/**
 * wolf_snd.c - wolf_snd.h.
 *
 * Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C) 2010-2026
 * Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#include "wolf_snd.h"

#include <string.h>

#include "wolf_sim.h"

#define SNDS     87                     /* effects for the speaker from chunk 0, for the sound card from 87, (174: recorded, none) */
#define SONGS    261
#define RATE     7042                   /* the recorded ones' */
#define HEAD     23                     /* an effect's: how long (4), how much it matters (2), its instrument (16), its octave (1) */
#define SPEAKER  2600                   /* how loud a PC's speaker is among the rest */

static uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* Which of them were recorded (wolfdigimap), and the channel kept for them: 0 his own gun, 1 a boss's, -1 any. */
static const struct { uint8_t sound, digi; int8_t ch; } k_digi[] = {
    { WOLF_SND_HALT, 0, -1 }, { WOLF_SND_DOGBARK, 1, -1 }, { WOLF_SND_CLOSEDOOR, 2, -1 }, { WOLF_SND_OPENDOOR, 3, -1 },
    { WOLF_SND_ATKMACHINEGUN, 4, 0 }, { WOLF_SND_ATKPISTOL, 5, 0 }, { WOLF_SND_ATKGATLING, 6, 0 }, { WOLF_SND_SCHUTZAD, 7, -1 },
    { WOLF_SND_GUTENTAG, 8, -1 }, { WOLF_SND_MUTTI, 9, -1 }, { WOLF_SND_BOSSFIRE, 10, 1 }, { WOLF_SND_SSFIRE, 11, -1 },
    { WOLF_SND_DEATHSCREAM1, 12, -1 }, { WOLF_SND_DEATHSCREAM2, 13, -1 }, { WOLF_SND_DEATHSCREAM3, 13, -1 },
    { WOLF_SND_TAKEDAMAGE, 14, -1 }, { WOLF_SND_PUSHWALL, 15, -1 }, { WOLF_SND_LEBEN, 20, -1 }, { WOLF_SND_NAZIFIRE, 21, -1 },
    { WOLF_SND_SLURPIE, 22, -1 }, { WOLF_SND_YEAH, 32, -1 },
};

/* How loud it is from there: both ears' steps added up, 0 .. 16 of 30 (wl_game.cpp's tables): to the side, and ahead. */
static const uint8_t k_far[8][8] = {
    { 0, 6, 7, 7, 8, 10, 12, 15 }, { 0, 4, 6, 7, 9, 11, 13, 15 }, { 1, 4, 6, 7, 9, 11, 13, 15 }, { 3, 4, 6, 8, 10, 12, 14, 15 },
    { 5, 6, 8, 9, 12, 13, 15, 16 }, { 8, 9, 10, 11, 13, 14, 15, 16 }, { 10, 11, 12, 13, 14, 15, 16, 16 }, { 12, 14, 14, 15, 16, 16, 16, 16 },
};

#define LOUD 64                         /* DOOM's own, as it comes: what is right here */

static int volume(const wolf_ear_t *e, int32_t x, int32_t y) {
    const int64_t dx = x - e->x, dy = y - e->y;
    const int32_t c = wolf_sin[e->angle + 90], s = wolf_sin[e->angle];
    int side = (int)((dx * s + dy * c) >> 32), ahead = (int)((dx * c - dy * s) >> 32);        /* in tiles */
    side = side < 0 ? -side : side;
    ahead = ahead < 0 ? -ahead : ahead;
    const int off = side < 8 && ahead < 8 ? k_far[side][ahead] : 16;
    return LOUD * (30 - off) / 30;
}

static void hold(wolf_snd_t *w, bool on) { if (w->hold) w->hold(w->ctx, on); }

/* ------------------------------------------------------------ what the player's task runs */

static void pitch(wolf_snd_t *w) {                      /* a 140th of a second of the effect: ALSoundService */
    doom_opl_t *const o = &w->s->mus.opl;
    if (!w->fx) return;
    const uint8_t b = *w->fx++;
    if (w->pc) w->pcStep = b ? (uint32_t)(((uint64_t)1193180 << 32) / ((uint64_t)b * 60 * DOOM_OPL_HZ)) : 0;
    else if (!b) doom_opl_write(o, 0xb0, 0);
    else {
        doom_opl_write(o, 0xa0, b);
        doom_opl_write(o, 0xb0, w->block);
    }
    if (--w->fxLeft) return;
    w->fx = NULL;
    w->priority = 0;
    if (w->pc) w->pcStep = 0; else doom_opl_write(o, 0xb0, 0);
}

static void tune(void *ctx, int32_t *to, int n) {       /* doom_snd_t.tune */
    wolf_snd_t *const w = (wolf_snd_t *)ctx;
    doom_opl_t *const o = &w->s->mus.opl;
    while (n > 0) {
        if (w->tick < 700) {                            /* a 700th of a second is over */
            w->tick += DOOM_OPL_HZ;
            if (++w->fifth == 5) { w->fifth = 0; pitch(w); }
            if (w->mus) {
                if (w->musWait) --w->musWait;
                for (int most = 200; !w->musWait && most; --most) {
                    doom_opl_write(o, w->musAt[0], w->musAt[1]);
                    w->musWait = u16(w->musAt + 2);
                    w->musAt += 4;
                    w->musLeft -= 4;
                    if (!w->musLeft) { w->musAt = w->mus; w->musLeft = w->musLen; w->musWait = 1; }
                }
            }
        }
        int k = (int)(w->tick / 1400) * 2;              /* (the chip is run by twos) */
        if (k < 2) k = 2;
        if (k > n) k = n;
        if (to) {
            doom_opl_run(o, to, k);
            if (w->pcStep) for (int i = 0; i < k; i++, w->pcPhase += w->pcStep) to[i] += w->pcPhase >> 31 ? SPEAKER : -SPEAKER;
            to += k;
        }
        n -= k;
        w->tick = w->tick > 700u * (unsigned)k ? w->tick - 700u * (unsigned)k : 0;
    }
}

/* ------------------------------------------------------------ the game's side */

static void still(wolf_snd_t *w) {                      /* the effect that runs stops */
    w->fx = NULL;
    w->pcStep = 0;
    w->priority = 0;
    doom_opl_write(&w->s->mus.opl, 0xb0, 0);
}

static void silence(wolf_snd_t *w) {                    /* the music: its notes go */
    w->mus = NULL;
    doom_opl_write(&w->s->mus.opl, 0xbd, 0);
    for (int i = 1; i < DOOM_OPL_VOICES; i++) doom_opl_write(&w->s->mus.opl, (uint8_t)(0xb0 + i), 0);
}

void wolf_snd_open(wolf_snd_t *w, doom_snd_t *s, void (*hold_)(void *, bool), void *ctx, const wolf_data_t *d, const uint8_t *audio) {
    memset(w, 0, sizeof *w);
    w->s = s;
    w->hold = hold_;
    w->ctx = ctx;
    w->d = d;
    w->audio = audio;
    w->effects = WOLF_FX_ADLIB;
    w->digital = w->music = 1;
    w->song = WOLF_MUS_NONE;
    w->tick = DOOM_OPL_HZ;
    for (int i = 0; i < DOOM_SND_FX; i++) w->ch[i].sound = -1;
    if (!s) return;
    hold(w, true);
    doom_snd_init(s, NULL, 0);
    doom_opl_write(&s->mus.opl, 0x01, 0x20);            /* (its waves may be chosen) */
    s->mus.volume = LOUD;
    s->tuneCtx = w;
    s->tune = tune;
    hold(w, false);
}

void wolf_snd_close(wolf_snd_t *w) {
    if (!w->s) return;
    hold(w, true);
    w->mus = w->fx = NULL;
    w->s->tune = NULL;
    for (int i = 0; i < DOOM_SND_FX; i++) doom_snd_stop(w->s, i);
    hold(w, false);
    w->s = NULL;
}

static const uint8_t *song_at(const wolf_snd_t *w, int song, uint32_t *n) {
    if (song < 0 || song >= WOLF_SONGS || !w->audio) return NULL;
    const uint32_t at = w->d->audio[SONGS + song], end = w->d->audio[SONGS + song + 1];
    if (end < at + 6) return NULL;
    uint32_t len = u16(w->audio + at), off = 2;         /* (its length first, unless that is 0) */
    if (!len) len = end - at, off = 0;
    if (len > end - at - off) len = end - at - off;
    *n = len & ~3u;
    return *n >= 8 ? w->audio + at + off : NULL;
}

static void start_song(wolf_snd_t *w) {
    uint32_t n = 0;
    const uint8_t *m = w->music ? song_at(w, w->song, &n) : NULL;
    if (!w->s) return;
    hold(w, true);
    silence(w);
    if (m) {
        w->musAt = m;
        w->musLen = w->musLeft = n;
        w->musWait = 1;
        w->mus = m;
    }
    hold(w, false);
}

void wolf_snd_song(wolf_snd_t *w, int song) {
    if (song == w->song) return;
    w->song = (int8_t)song;
    start_song(w);
}

void wolf_snd_set(wolf_snd_t *w, int effects, bool digital, bool music) {
    const bool tunes = w->music != (uint8_t)music;
    if (w->s) {
        hold(w, true);
        if (w->effects != effects) still(w);
        if (!digital) for (int i = 0; i < DOOM_SND_FX; i++) doom_snd_stop(w->s, i);
        hold(w, false);
    }
    w->effects = (uint8_t)effects;
    w->digital = digital;
    w->music = music;
    if (tunes) start_song(w);
}

static const uint8_t *recorded(const wolf_snd_t *w, int sound, int *n, int *ch) {
    for (unsigned i = 0; i < sizeof k_digi / sizeof *k_digi; i++) {
        if (k_digi[i].sound != sound) continue;
        int size;
        const uint8_t *t = wolf_page(w->d, w->d->pages - 1, &size);         /* the last page: where each begins, how long it is */
        const int k = k_digi[i].digi * 4;
        if (!t || k + 4 > size) return NULL;
        int one;
        const int page = w->d->sounds + (int)u16(t + k);
        const uint8_t *p = wolf_page(w->d, page, &one);
        *n = (int)u16(t + k + 2);
        *ch = k_digi[i].ch;
        return p && *n > 0 && p + *n <= w->d->swap + w->d->swapSize ? p : NULL;
    }
    return NULL;
}

static const uint8_t *effect(const wolf_snd_t *w, int sound, int way, uint32_t *n) {        /* way: WOLF_FX_*; past its head */
    if (sound < 0 || sound >= SNDS || !w->audio || way == WOLF_FX_NONE) return NULL;
    const uint32_t at = w->d->audio[sound + (way == WOLF_FX_ADLIB ? SNDS : 0)], end = w->d->audio[sound + (way == WOLF_FX_ADLIB ? SNDS : 0) + 1];
    const uint32_t head = way == WOLF_FX_ADLIB ? HEAD : 6;
    if (end <= at + head) return NULL;
    *n = u32(w->audio + at);
    if (*n > end - at - head) *n = end - at - head;
    return *n ? w->audio + at + head : NULL;
}

int wolf_snd_ms(const wolf_snd_t *w, int sound) {
    int n, ch;
    uint32_t k;
    if (w->digital && recorded(w, sound, &n, &ch)) return n * 1000 / RATE;
    return effect(w, sound, w->effects ? w->effects : WOLF_FX_ADLIB, &k) ? (int)(k * 1000 / 140) : 0;
}

static int play(wolf_snd_t *w, int sound, int vol, bool at, int32_t x, int32_t y) {
    int n, ch;
    if (sound < 0 || sound >= SNDS) return 0;
    const uint8_t *p = w->digital ? recorded(w, sound, &n, &ch) : NULL;
    if (p) {
        if (w->s) {
            hold(w, true);
            if (ch < 0) {                               /* a free one, else the one that began first */
                ch = 2 + w->next % (DOOM_SND_FX - 2);
                for (int i = 2; i < DOOM_SND_FX; i++) if (!doom_snd_on(w->s, i)) { ch = i; break; }
                w->next = (uint8_t)(ch - 1);
            }
            doom_snd_raw(w->s, ch, p, n, RATE, vol);
            hold(w, false);
            w->ch[ch].sound = (int8_t)sound;
            w->ch[ch].at = at;
            w->ch[ch].x = x;
            w->ch[ch].y = y;
        }
        return n * 1000 / RATE;
    }
    uint32_t len;
    const uint8_t *from = effect(w, sound, w->effects, &len);
    if (!from) return 0;
    const bool pc = w->effects == WOLF_FX_SPEAKER;
    const uint8_t *const head = from - (pc ? 6 : HEAD);
    const uint16_t priority = (uint16_t)u16(head + 4);
    if (!w->s) return (int)(len * 1000 / 140);
    if (priority < w->priority) return 0;               /* what runs matters more */
    doom_opl_t *const o = &w->s->mus.opl;
    hold(w, true);
    still(w);
    if (!pc) {                                          /* AlSetChanInst, on the first voice */
        static const uint8_t reg[10] = { 0x20, 0x23, 0x40, 0x43, 0x60, 0x63, 0x80, 0x83, 0xe0, 0xe3 };
        for (int i = 0; i < 10; i++) doom_opl_write(o, reg[i], head[6 + i]);
        doom_opl_write(o, 0xc0, 0);
        w->block = (uint8_t)((head[22] & 7) << 2 | 0x20);
    }
    w->pc = pc;
    w->pcPhase = 0;
    w->fxLeft = len;
    w->fx = from;
    w->priority = priority ? priority : 1;
    hold(w, false);
    return (int)(len * 1000 / 140);
}

int wolf_snd_play(wolf_snd_t *w, int sound) { return play(w, sound, LOUD, false, 0, 0); }
int wolf_snd_at(wolf_snd_t *w, int sound, const wolf_ear_t *ear, int32_t x, int32_t y) { return play(w, sound, volume(ear, x, y), true, x, y); }

void wolf_snd_ear(wolf_snd_t *w, const wolf_ear_t *ear) {
    if (!w->s) return;
    for (int i = 0; i < DOOM_SND_FX; i++) {
        if (w->ch[i].sound < 0) continue;
        if (!doom_snd_on(w->s, i)) w->ch[i].sound = -1;
        else if (w->ch[i].at) doom_snd_volume(w->s, i, volume(ear, w->ch[i].x, w->ch[i].y));
    }
}

bool wolf_snd_on(const wolf_snd_t *w) {
    if (!w->s) return false;
    if (w->priority) return true;
    for (int i = 0; i < DOOM_SND_FX; i++) if (doom_snd_on(w->s, i)) return true;
    return false;
}
