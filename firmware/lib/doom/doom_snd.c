/* doom_snd.c - DOOM's effects and music, mixed (doom_snd.h). */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_snd.h"

#include <string.h>

enum { HEAD = 8, PAD = 16 };            /* a DS lump's header; what its recording has too much at either end */

/* The songs against the effects: on a beeper they are lost behind them as a PC has them, and some are a quarter as loud
 * as others. So each is brought up until it goes this far from one sample to the next (which is what a beeper has of it: the
 * high notes), from LEAST to MOST times a PC's. A loud one comes down within a tenth of a second, a quiet one up by 4 dB
 * in one, and where a song pauses it stays as it is. */
#define STEPS 655.0f
#define LEAST 3.0f
#define MOST  24.0f

static int in127(int v) { return v < 0 ? 0 : v > 127 ? 127 : v; }

bool doom_snd_init(doom_snd_t *s, const uint8_t *genmidi, int n)
{
    memset(s->fx, 0, sizeof s->fx);
    s->full = 64;
    s->was = 0;
    s->steps = 0;
    s->up = 2 * LEAST;
    s->tune = NULL;
    return doom_mus_init(&s->mus, genmidi, n);
}

bool doom_snd_raw(doom_snd_t *s, int ch, const uint8_t *from, int n, uint32_t hz, int volume)
{
    s->fx[ch].at = NULL;
    if (!from || n <= 0 || hz < 2000 || hz > DOOM_OPL_HZ) return false;
    /* each byte is held until the next one is due, and a low-pass at half their rate takes the edges off */
    const float follow = 3.14f * (float)hz / DOOM_OPL_HZ;
    s->fx[ch].end = from + n;
    s->fx[ch].again = NULL;
    s->fx[ch].frac = 0;
    s->fx[ch].step = (uint32_t)(((uint64_t)hz << 16) / DOOM_OPL_HZ);
    s->fx[ch].soft = (from[0] - 128) * 256;
    s->fx[ch].by = (uint16_t)(32768 * follow / (1 + follow));
    s->fx[ch].volume = (uint8_t)in127(volume);
    s->fx[ch].at = from;
    return true;
}

bool doom_snd_start(doom_snd_t *s, int ch, const uint8_t *lump, int n, int volume)
{
    s->fx[ch].at = NULL;
    if (!lump || n < HEAD || lump[0] != 3 || lump[1]) return false;
    const uint32_t rate = lump[2] | (uint32_t)lump[3] << 8;
    uint32_t len = lump[4] | (uint32_t)lump[5] << 8 | (uint32_t)lump[6] << 16 | (uint32_t)lump[7] << 24;
    if (len > (uint32_t)(n - HEAD)) len = (uint32_t)(n - HEAD);
    if (len <= 2 * PAD) return false;
    return doom_snd_raw(s, ch, lump + HEAD + PAD, (int)len - 2 * PAD, rate, volume);
}

void doom_snd_again(doom_snd_t *s, int ch, const uint8_t *from) { s->fx[ch].again = from < s->fx[ch].end ? from : NULL; }
void doom_snd_volume(doom_snd_t *s, int ch, int volume) { s->fx[ch].volume = (uint8_t)in127(volume); }
void doom_snd_stop(doom_snd_t *s, int ch) { s->fx[ch].at = NULL; }

void doom_snd_drop(doom_snd_t *s)
{
    for (int i = 0; i < DOOM_SND_FX; ++i) s->fx[i].at = NULL;
    s->tune = NULL;
    doom_mus_stop(&s->mus);
    s->mus.bank = NULL;
}

static void effect(doom_snd_t *s, int ch, int32_t *to, int n)
{
    const uint8_t *at = s->fx[ch].at, *const end = s->fx[ch].end;
    uint32_t frac = s->fx[ch].frac;
    const uint32_t step = s->fx[ch].step;
    int32_t soft = s->fx[ch].soft;
    const int by = s->fx[ch].by, volume = s->fx[ch].volume * 257;          /* (of 255: each side's share of a PC's two) */
    while (n && at < end) {
        const int32_t now = (*at - 128) * 256;
        do {
            soft += (now - soft) * by >> 15;
            *to++ += soft * volume >> 16;
            frac += step;
            --n;
        } while (n && frac < 65536);
        at += frac >> 16;
        frac &= 65535;
        if (at >= end && s->fx[ch].again) at = s->fx[ch].again;
    }
    s->fx[ch].at = at < end ? at : NULL;
    s->fx[ch].frac = frac;
    s->fx[ch].soft = soft;
}

static void level(doom_snd_t *s, int32_t *to, int n)
{
    uint32_t sum = 0;
    for (int i = 0; i < n; ++i) {
        const int32_t d = to[i] - s->was;
        sum += (uint32_t)(d < 0 ? -d : d);
        s->was = to[i];
    }
    const float now = (float)sum / n, t = n / 128.0f, from = s->up;        /* (128 samples: 2.6 ms) */
    float to1 = from;
    if (now > 1) {
        s->steps += (now - s->steps) * t * (now > s->steps ? 0.04f : 0.0012f);
        /* (DOOM's volume has turned the chip down already: it stays so) */
        to1 = STEPS * s->mus.volume / 64 / s->steps;
        to1 = to1 < LEAST ? LEAST : to1 > MOST ? MOST : to1;
        const float down = from * (1 - 0.03f * t), up = from * (1 + 0.0011f * t);
        to1 = to1 < down ? down : to1 > up ? up : to1;
    }
    s->up = to1;
    float g = from;
    const float dg = (to1 - from) / n;
    for (int i = 0; i < n; ++i, g += dg) to[i] = (int32_t)(to[i] * g);
}

float doom_snd_loud(const doom_snd_t *s)
{
    const int v = s->full > s->mus.volume ? s->full : s->mus.volume;
    return v >= 64 ? 1 : v / 64.0f;
}

void doom_snd_run(doom_snd_t *s, int32_t *to, int n)
{
    memset(to, 0, (size_t)n * sizeof *to);
    if (s->tune) s->tune(s->tuneCtx, to, n);
    else doom_mus_run(&s->mus, to, n);
    level(s, to, n);
    for (int i = 0; i < DOOM_SND_FX; ++i)
        if (s->fx[i].at) effect(s, i, to, n);
}

void doom_snd_skip(doom_snd_t *s, int n)
{
    if (s->tune) s->tune(s->tuneCtx, NULL, n);
    else doom_mus_skip(&s->mus, n);
    for (int i = 0; i < DOOM_SND_FX; ++i) {
        if (!s->fx[i].at) continue;
        const uint64_t on = s->fx[i].frac + (uint64_t)s->fx[i].step * (unsigned)n;
        s->fx[i].frac = (uint32_t)on & 65535;
        if (on >> 16 < (uint64_t)(s->fx[i].end - s->fx[i].at)) s->fx[i].at += on >> 16;
        else s->fx[i].at = s->fx[i].again;
    }
}

#endif /* RB_DOOM */
