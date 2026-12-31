/* doom_mus.c - DOOM's songs (doom_mus.h). */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_mus.h"

#include <math.h>
#include <string.h>

enum { DRUMS = 15 };                    /* the channel that plays them */
enum { INSTR = 36, FIXED = 1, TWO = 4 };          /* GENMIDI: a record's size, its flags */

static int rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static const uint8_t *instr(const doom_mus_t *m, int i) { return m->bank + i * INSTR; }
static const uint8_t *half(const doom_mus_t *m, int i, int second) { return instr(m, i) + (second ? 20 : 4); }   /* 16 bytes */

/* ------------------------------------------------------------ a voice */

/* How loud a MIDI loudness is to the chip, 0 .. 127 (the driver's own table). */
static const uint8_t k_loud[128] = {
    0, 1, 3, 5, 6, 8, 10, 11, 13, 14, 16, 17, 19, 20, 22, 23, 25, 26, 27, 29, 30, 32, 33, 34, 36, 37, 39, 41, 43, 45, 47, 49,
    50, 52, 54, 55, 57, 59, 60, 61, 63, 64, 66, 67, 68, 69, 71, 72, 73, 74, 75, 76, 77, 79, 80, 81, 82, 83, 84, 84, 85, 86, 87, 88,
    89, 90, 91, 92, 92, 93, 94, 95, 96, 96, 97, 98, 99, 99, 100, 101, 101, 102, 103, 103, 104, 105, 105, 106, 107, 107, 108, 109, 109, 110, 110, 111,
    112, 112, 113, 113, 114, 114, 115, 115, 116, 117, 117, 118, 118, 119, 119, 120, 120, 121, 121, 122, 122, 123, 123, 123, 124, 124, 125, 125, 126, 126, 127, 127,
};

static int op1(int v) { return v / 3 * 8 + v % 3; }            /* the modulator's place in the registers; the carrier's is 3 on */

static void operator_is(doom_opl_t *o, int at, const uint8_t *p, bool silent, uint8_t *level)
{
    *level = (uint8_t)(p[4] | (silent ? 0x3f : p[5]));
    doom_opl_write(o, (uint8_t)(0x40 + at), *level);
    doom_opl_write(o, (uint8_t)(0x20 + at), p[0]);
    doom_opl_write(o, (uint8_t)(0x60 + at), p[1]);
    doom_opl_write(o, (uint8_t)(0x80 + at), p[2]);
    doom_opl_write(o, (uint8_t)(0xe0 + at), p[3]);
}

static void voice_loud(doom_mus_t *m, int v, int velocity)
{
    const uint8_t *h = half(m, m->v[v].instr, m->v[v].second);
    m->v[v].loud = (uint8_t)velocity;
    const int full = (k_loud[velocity] * 2 * (k_loud[m->ch[m->v[v].ch].volume] + 1)) >> 9, car = 0x3f - full;
    if (car == (m->v[v].car & 0x3f)) return;
    m->v[v].car = (uint8_t)(car | (m->v[v].car & 0xc0));
    doom_opl_write(&m->opl, (uint8_t)(0x43 + op1(v)), m->v[v].car);
    if (!(h[6] & 1) || h[5] == 0x3f) return;           /* the modulator is only heard where the two add up */
    const int mod = (h[5] > car ? h[5] : car) | (m->v[v].mod & 0xc0);
    if (mod == m->v[v].mod) return;
    m->v[v].mod = (uint8_t)mod;
    doom_opl_write(&m->opl, (uint8_t)(0x40 + op1(v)), (uint8_t)(mod | (h[4] & 0xc0)));
}

/* The pitch's registers: a half tone is 32 steps, the wheel's whole way four of them. */
static int pitch(const doom_mus_t *m, int v)
{
    const uint8_t *in = instr(m, m->v[v].instr);
    int note = m->v[v].note;
    if (!(rd16(in) & FIXED)) note += (int16_t)rd16(half(m, m->v[v].instr, m->v[v].second) + 14);
    while (note < 0) note += 12;
    while (note > 95) note -= 12;
    int i = 64 + 32 * note + m->ch[m->v[v].ch].bend;
    if (m->v[v].second) i += in[2] / 2 - 64;
    if (i < 0) i = 0;
    int octave = i < 284 ? 0 : (i - 284) / 384;
    const int in_it = i < 284 ? i - 284 : (i - 284) % 384;
    if (octave > 7) octave = 7;
    if (in_it == 383) return 876 | octave << 10;       /* (a slip in the driver's table) */
    return (int)(513 * exp2f(in_it / 384.0f) + 0.0005f) | octave << 10;
}

static void voice_pitch(doom_mus_t *m, int v)
{
    const int f = pitch(m, v);
    if (f == m->v[v].freq) return;
    m->v[v].freq = (uint16_t)f;
    doom_opl_write(&m->opl, (uint8_t)(0xa0 + v), (uint8_t)f);
    doom_opl_write(&m->opl, (uint8_t)(0xb0 + v), (uint8_t)(f >> 8 | 0x20));
}

static void let_go(doom_mus_t *m, int k)               /* the k-th of those that sound */
{
    const int v = m->used[k];
    doom_opl_write(&m->opl, (uint8_t)(0xb0 + v), (uint8_t)(m->v[v].freq >> 8));
    memmove(m->used + k, m->used + k + 1, (size_t)(--m->usedN - k));
    m->free[m->freeN++] = (uint8_t)v;
}

static void voice_on(doom_mus_t *m, int ch, int in, int second, int note, int key, int velocity)
{
    if (!m->freeN) return;
    const int v = m->free[0];
    memmove(m->free, m->free + 1, --m->freeN);
    m->used[m->usedN++] = (uint8_t)v;
    m->v[v].ch = (uint8_t)ch;
    m->v[v].key = (uint8_t)key;
    m->v[v].note = (uint8_t)(rd16(instr(m, in)) & FIXED ? instr(m, in)[3] : note);
    if (!m->v[v].set || m->v[v].instr != in || m->v[v].second != second) {
        const uint8_t *h = half(m, in, second);
        m->v[v].set = true;
        m->v[v].instr = (uint8_t)in;
        m->v[v].second = (uint8_t)second;
        operator_is(&m->opl, op1(v) + 3, h + 7, true, &m->v[v].car);
        operator_is(&m->opl, op1(v), h, h[6] & 1, &m->v[v].mod);
        doom_opl_write(&m->opl, (uint8_t)(0xc0 + v), (uint8_t)(h[6] | 0x30));
    }
    voice_loud(m, v, velocity);
    m->v[v].freq = 0;
    voice_pitch(m, v);
}

/* ------------------------------------------------------------ the song's events */

static void note_off(doom_mus_t *m, int ch, int key)   /* (-1: all of the channel's) */
{
    for (int k = 0; k < m->usedN; ++k)
        if (m->v[m->used[k]].ch == ch && (key < 0 || m->v[m->used[k]].key == key)) let_go(m, k--);
}

static void note_on(doom_mus_t *m, int ch, int key, int velocity)
{
    if (!velocity) {
        note_off(m, ch, key);
        return;
    }
    int in = m->ch[ch].instr, note = key;
    if (ch == DRUMS) {
        if (key < 35 || key > 81) return;
        in = 128 + key - 35;
        note = 60;
    }
    if (!m->freeN) {                    /* one gives way: an instrument's second voice, or the highest channel's */
        int out = 0;
        for (int k = 0; k < m->usedN; ++k)
            if (m->v[m->used[k]].second || m->v[m->used[k]].ch >= m->v[m->used[out]].ch) out = k;
        let_go(m, out);
    }
    voice_on(m, ch, in, 0, note, key, velocity);
    if (rd16(instr(m, in)) & TWO) voice_on(m, ch, in, 1, note, key, velocity);
}

static void channel_loud(doom_mus_t *m, int ch, int volume)
{
    m->ch[ch].base = (uint8_t)volume;
    m->ch[ch].volume = (uint8_t)(volume > m->volume ? m->volume : volume);
    for (int k = 0; k < m->usedN; ++k)
        if (m->v[m->used[k]].ch == ch) voice_loud(m, m->used[k], m->v[m->used[k]].loud);
}

static void wheel(doom_mus_t *m, int ch, int to)       /* 0 .. 255, 128 the middle: two half tones either way */
{
    uint8_t moved[DOOM_OPL_VOICES];
    int n = 0, left = 0;
    m->ch[ch].bend = (int8_t)(to / 2 - 64);
    for (int k = 0; k < m->usedN; ++k) {               /* (the ones it moves count as the newest from then on) */
        const uint8_t v = m->used[k];
        if (m->v[v].ch != ch) m->used[left++] = v;
        else {
            voice_pitch(m, v);
            moved[n++] = v;
        }
    }
    memcpy(m->used + left, moved, (size_t)n);
}

static void from_start(doom_mus_t *m)
{
    m->at = m->start;
    for (int i = 0; i < 16; ++i) {
        m->ch[i].instr = 0;
        m->ch[i].base = 100;
        m->ch[i].volume = m->volume < 100 ? m->volume : 100;
        m->ch[i].velocity = 127;
        m->ch[i].bend = 0;
    }
}

static int next(doom_mus_t *m) { return m->at < m->len ? m->song[m->at++] : -1; }

/* Everything up to the next wait. False: the song is over. */
static bool events(doom_mus_t *m)
{
    for (;;) {
        const int e = next(m), ch = e & 15;
        int a, b;
        if (e < 0) return false;
        switch (e >> 4 & 7) {
        case 0:
            if ((a = next(m)) < 0) return false;
            note_off(m, ch, a & 127);
            break;
        case 1:
            if ((a = next(m)) < 0) return false;
            if (a & 128) {
                if ((b = next(m)) < 0) return false;
                m->ch[ch].velocity = b & 127;
            }
            note_on(m, ch, a & 127, m->ch[ch].velocity);
            break;
        case 2:
            if ((a = next(m)) < 0) return false;
            wheel(m, ch, a);
            break;
        case 3:
            if ((a = next(m)) < 0) return false;
            if (a == 11) note_off(m, ch, -1);
            break;
        case 4:
            if ((a = next(m)) < 0 || (b = next(m)) < 0) return false;
            if (a == 0) m->ch[ch].instr = b & 127;
            else if (a == 3) channel_loud(m, ch, b & 127);
            break;
        case 5:
            break;
        default:
            return false;
        }
        if (!(e & 128)) continue;
        uint32_t ticks = 0;
        do {
            if ((a = next(m)) < 0) return false;
            ticks = ticks << 7 | (a & 127);
            if (ticks > 40000) ticks = 40000;          /* (five minutes) */
        } while (a & 128);
        if (!ticks) continue;
        m->wait += (int32_t)ticks * DOOM_OPL_HZ;
        return true;
    }
}

/* The events due now. */
static void turn(doom_mus_t *m)
{
    while (m->wait <= 0) {
        if (events(m)) continue;
        if (!m->loop) {
            doom_mus_stop(m);
            return;
        }
        from_start(m);                  /* again, 5 ms on */
        m->wait += DOOM_OPL_HZ / 200 * DOOM_MUS_HZ;
    }
}

/* ------------------------------------------------------------ the player */

static void card_is(doom_mus_t *m)      /* the chip as the driver leaves it at the start */
{
    doom_opl_t *o = &m->opl;
    doom_opl_init(o);
    doom_opl_write(o, 0x01, 0x20);
    doom_opl_write(o, 0x08, 0x40);
    m->usedN = 0;
    m->freeN = DOOM_OPL_VOICES;
    for (int i = 0; i < DOOM_OPL_VOICES; ++i) {
        m->free[i] = (uint8_t)i;
        m->v[i].set = false;
    }
}

bool doom_mus_init(doom_mus_t *m, const uint8_t *genmidi, int n)
{
    memset(m, 0, sizeof *m);
    m->volume = 127;
    card_is(m);
    if (!genmidi || n < 8 + 175 * INSTR || memcmp(genmidi, "#OPL_II#", 8)) return false;
    m->bank = genmidi + 8;
    return true;
}

bool doom_mus_play(doom_mus_t *m, const uint8_t *song, int n, bool loop)
{
    doom_mus_stop(m);
    if (!m->bank || !song || n < 16 || memcmp(song, "MUS\x1a", 4) || rd16(song + 6) >= n) return false;
    m->song = song;
    m->len = n;
    m->start = rd16(song + 6);
    m->loop = loop;
    m->paused = false;
    m->wait = 0;
    from_start(m);
    m->playing = true;
    return true;
}

void doom_mus_stop(doom_mus_t *m)
{
    while (m->usedN) let_go(m, 0);
    m->playing = false;
    m->song = NULL;
}

void doom_mus_pause(doom_mus_t *m, bool on)
{
    if (on && !m->paused)
        for (int k = 0; k < m->usedN; ++k)             /* (the driver lets the drums ring) */
            if (m->v[m->used[k]].ch != DRUMS) doom_opl_write(&m->opl, (uint8_t)(0xb0 + m->used[k]), (uint8_t)(m->v[m->used[k]].freq >> 8));
    m->paused = on;
}

void doom_mus_volume(doom_mus_t *m, int volume)
{
    volume = volume < 0 ? 0 : volume > 127 ? 127 : volume;
    if (volume == m->volume) return;
    m->volume = (uint8_t)volume;
    for (int i = 0; i < 16; ++i) channel_loud(m, i, i == DRUMS ? volume : m->ch[i].base);
}

void doom_mus_run(doom_mus_t *m, int32_t *to, int n)
{
    while (n > 0) {
        int k = n;
        if (m->playing && !m->paused) {
            turn(m);
            if (m->playing) {
                const int due = (m->wait + DOOM_MUS_HZ - 1) / DOOM_MUS_HZ;
                if (k > due) k = (due + 1) & ~1;
                if (k > n) k = n;
                m->wait -= k * DOOM_MUS_HZ;
            }
        }
        doom_opl_run(&m->opl, to, k);
        to += k;
        n -= k;
    }
}

void doom_mus_skip(doom_mus_t *m, int n)
{
    if (!m->playing || m->paused) return;
    m->wait -= n * DOOM_MUS_HZ;
    turn(m);
}

#endif /* RB_DOOM */
