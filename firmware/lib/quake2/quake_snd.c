/**
 * quake_snd.c - Quake 2's sounds on the Recon, in place of its snd_dma.c and snd_mix.c: what is to be heard is handed to
 * doom_snd.h's eight voices, which a task of the host's mixes, so a slow picture holds up no sound. How loud one is, by
 * where it is, is the game's own rule; snd_mem.c still reads them.
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE

#include "q2/client/client.h"
#include "q2/client/snd_loc.h"
#include "quake_int.h"

#define VOICES DOOM_SND_FX
#define RATE   11025
#define WAITS  24
#define LATE   400                      /* ms: off the card later than this it is not started any more */
#define SOUND_FULLVOLUME 80             /* (the game's own two, as snd_dma.c had them) */
#define SOUND_LOOPATTENUATE 0.003f

static int s_registration_sequence;
static qboolean s_registering;
static int sound_started;
dma_t dma;
vec3_t listener_origin;
#define MAX_SFX 320
sfx_t known_sfx[MAX_SFX];
int num_sfx;
cvar_t *s_volume, *s_loadas8bit, *s_cachesize;
int snd_cache_bytes;
extern unsigned snd_lru_clock;

/* A voice, as the game's channels: whose it is, where, how loud. */
static struct {
    sfx_t *sfx;
    int ent, ch, vol, now;              /* 0 .. 255; as it is heard now */
    float mult;
    qboolean fixed, loops, keeps;       /* loops: an entity's hum; keeps: still to be heard */
    vec3_t at;
    unsigned since;
} v[VOICES];
static struct { sfx_t *sfx; int ent, ch, vol; float mult; qboolean fixed; vec3_t at; int when; } wait_[WAITS];
static unsigned s_count;

static void hold(bool on) { if (H->snd && H->snd_hold) H->snd_hold(H->ctx, on); }

static void quiet(int i) {
    if (!v[i].sfx) return;
    hold(true);
    if (H->snd) doom_snd_stop(H->snd, i);
    hold(false);
    v[i].sfx = NULL;
}

static int loud(int vol) {              /* 0 .. 255 as the voices have it, with the game's own volume */
    const float by = s_volume ? s_volume->value : 1;
    const int l = (int)(vol * 127 * (by < 0 ? 0 : by > 1 ? 1 : by)) / 255;
    return l > 127 ? 127 : l;
}

static int heard(int ent, qboolean fixed, const vec3_t at, int vol, float mult) {
    vec3_t o, d;
    if (cls.state != ca_active || ent == cl.playernum + 1) return vol;
    if (fixed) VectorCopy(at, o);
    else CL_GetEntitySoundOrigin(ent, o);
    VectorSubtract(o, listener_origin, d);
    float dist = VectorLength(d) - SOUND_FULLVOLUME;
    if (dist < 0) dist = 0;
    const int l = (int)(vol * (1 - dist * mult));
    return l > 0 ? l : 0;
}

static void begin(int i, sfx_t *sfx, sfxcache_t *sc, int vol, qboolean loops) {
    hold(true);
    if (H->snd) {
        doom_snd_raw(H->snd, i, sc->data, sc->length, RATE, loud(vol));
        if (loops || sc->loopstart >= 0) doom_snd_again(H->snd, i, sc->loopstart > 0 && sc->loopstart < sc->length ? sc->data + sc->loopstart : sc->data);
    }
    hold(false);
    memset(&v[i], 0, sizeof v[i]);
    v[i].sfx = sfx;
    v[i].now = vol;
    v[i].loops = loops;
    v[i].keeps = true;
    v[i].since = ++s_count;
}

/* One to take: the same entity's on the same channel, a free one, else the least heard, never a louder one for a softer. */
static int pick(int ent, int ch, int vol) {
    int best = -1, least = vol + 1;
    for (int i = 0; i < VOICES; i++) if (v[i].sfx && !v[i].loops && ch && v[i].ent == ent && v[i].ch == ch) return i;
    for (int i = 0; i < VOICES; i++) if (!v[i].sfx) return i;
    for (int i = 0; i < VOICES; i++) {
        const int l = v[i].loops ? v[i].now / 2 : v[i].ent == cl.playernum + 1 ? v[i].now + 64 : v[i].now;
        if (l < least) least = l, best = i;
    }
    return best;
}

/* ------------------------------------------------------------------ off the card, while the game goes on
 *
 * A sound that is not in memory takes the card 50 to 150 ms, and no picture may wait that long. So what is wanted is asked
 * for here and read by the host's other task (doom_host_t.later), one job at a time: where the samples of some sounds lie
 * (their files' heads), or the samples of one, made into ours as snd_mem.c makes them. S_Update looks how far it is, once
 * a picture. Nothing wanted: it reads ahead, as long as there is room. */

enum { KNOWN_NOT, KNOWN, KNOWN_BAD };
typedef struct { uint8_t is, width; bool ours; uint32_t at; int rate, samples, loop; } head_t;      /* ours: in sounds.q2s */
static head_t head[MAX_SFX];
static int want[MAX_SFX];               /* cls.realtime when it was last asked for, 0: not */

#define HEADS 8
static struct {
    int is;                             /* 0 nothing to do, 1 at work, 2 done */
    bool stop;                          /* atomic: both tasks look at it */
    bool good;
    bool music;                         /* the CD's next pieces (mus_card) */
    int n, who[HEADS];                  /* n heads, or 0: the samples of who[0] */
    head_t to[HEADS];
    uint32_t file[HEADS];
    int size[HEADS];
    sfxcache_t *sc;
} job;

static bool stopped(void) { return __atomic_load_n(&job.stop, __ATOMIC_ACQUIRE); }
static bool card(uint32_t at, void *to, uint32_t n) { return !stopped() && at + n <= H->wad_size && H->wad_read(H->ctx, at, to, n); }
static uint32_t le(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static bool chunk(uint32_t file, int size, int *at, const char *name, int *n) {
    uint8_t c[8];
    while (*at + 8 <= size) {
        if (!card(file + *at, c, 8)) return false;
        *n = (int)le(c + 4);
        if (*n < 0) return false;
        if (!memcmp(c, name, 4)) return true;
        *at += 8 + ((*n + 1) & ~1);
    }
    return false;
}

static void read_head(uint32_t file, int size, head_t *h) {     /* as snd_mem.c's S_ReadWavinfo */
    uint8_t b[16];
    int at = 12, n;
    h->is = KNOWN_BAD;
    if (size < 12 || !card(file + 8, b, 4) || memcmp(b, "WAVE", 4) || !chunk(file, size, &at, "fmt ", &n) || !card(file + at + 8, b, 16)) return;
    if ((b[0] | b[1] << 8) != 1 || (b[2] | b[3] << 8) != 1) return;
    h->rate = (int)le(b + 4);
    h->width = (uint8_t)((b[14] | b[15] << 8) / 8);
    h->loop = -1;
    h->samples = 0;
    if (h->width < 1 || h->width > 2 || h->rate < 1) return;
    at = 12;
    if (chunk(file, size, &at, "cue ", &n) && card(file + at + 32, b, 4)) {
        h->loop = (int)le(b);
        at += 8 + ((n + 1) & ~1);
        if (chunk(file, size, &at, "LIST", &n) && at + 32 <= size && card(file + at + 28, b, 4) && !memcmp(b, "mark", 4) && card(file + at + 24, b, 4))
            h->samples = h->loop + (int)le(b);
    }
    at = 12;
    if (!chunk(file, size, &at, "data", &n)) return;
    if (n > size - at - 8) n = size - at - 8;
    if (!h->samples || h->samples > n / h->width) h->samples = n / h->width;
    h->at = file + (uint32_t)at + 8;
    if (!stopped() && h->samples > 0) h->is = KNOWN;
}

/* ------------------------------------------------------------------ sounds.q2s
 *
 * What the levels use of the pak's sounds, as they are played: 11 kHz, 8 bit. A quarter of the bytes, and where each is
 * is known at once. Made on the card, beside the saved games, when the game is opened for the first time. The card and
 * the screen are on the same wires: what is not read while the game is played is what lets its pictures through.
 *   pack_t, its things, then the samples */

extern const char *const q2_sound_names[];
typedef struct { uint32_t hash, at; int n, loop; } snd_thing_t;
typedef struct { char is[4]; uint32_t version, pak, names, count; } pack_t;
#define PACK_FILE "sounds.q2s"
#define PACK_VERSION 1u
#define LONG (20 * 1024)                /* longer ones are read when they are to be heard, the others as a level begins */
static struct { void *f; snd_thing_t *t; int n; } pack;

static uint32_t hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint32_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s)) * 16777619u;
    return h;
}

int S_IsLong(const sfx_t *sfx) { return sfx->cache && sfx->cache->length > LONG; }

static bool pack_read(uint32_t at, void *to, int n) { return H->seek(H->ctx, pack.f, (int)at) && H->read(H->ctx, pack.f, to, n) == n; }

static inline int pcm(const uint8_t *in, int w, int i) { return w == 2 ? (int16_t)(in[2 * i] | in[2 * i + 1] << 8) : (in[i] - 128) * 256; }

/* h's n samples, out of the pak. From 22 kHz what is above the new half is filtered out first, or it comes back as a
 * hiss; the rest stays as it is (a half-band filter: whole up to 4 kHz). */
static bool pack_put(void *f, const head_t *h, int n, uint8_t *in, uint8_t *out, int cap) {
    const int step = (int)((float)h->rate / RATE * 256), most = cap / h->width;
    int from = 0, have = 0, o = 0;
    for (int i = 0, frac = 0; i < n; i++, frac += step) {
        const int a = frac >> 8, lo = a < 3 ? 0 : a - 3, hi = a + 3 < h->samples ? a + 3 : h->samples - 1;
        if (lo < from || hi >= from + have) {
            from = lo;
            have = h->samples - from < most ? h->samples - from : most;
            if (!q2_pak_read(h->at + (uint32_t)(from * h->width), in, (uint32_t)(have * h->width))) return false;
        }
        int v = pcm(in, h->width, a - from);
        if (step == 512) {
            static const int8_t by[4] = { 16, 9, 0, -1 };
            v *= by[0];
            for (int k = 1; k < 4; k++) v += by[k] * (pcm(in, h->width, (a - k < lo ? lo : a - k) - from) + pcm(in, h->width, (a + k > hi ? hi : a + k) - from));
            v /= 32;
        }
        v = (v + 128) >> 8;
        out[o++] = (uint8_t)((v > 127 ? 127 : v < -128 ? -128 : v) + 128);
        if (o == cap || i == n - 1) {
            if (H->write(H->ctx, f, out, o) != o) return false;
            o = 0;
        }
    }
    return true;
}

static bool pack_there(uint32_t names, int total) {
    pack_t h;
    const int bytes = total * (int)sizeof *pack.t;
    pack.f = H->open(H->ctx, PACK_FILE, false);
    if (pack.f && pack_read(0, &h, sizeof h) && !memcmp(h.is, "Q2SP", 4) && h.version == PACK_VERSION && h.pak == H->wad_size && h.names == names
        && h.count == (uint32_t)total && pack_read(sizeof h, pack.t, bytes)
        && H->size(H->ctx, pack.f) == (int)pack.t[total - 1].at + pack.t[total - 1].n) { pack.n = total; return true; }
    if (pack.f) H->close(H->ctx, pack.f);
    pack.f = NULL;
    return false;
}

void quake_pack_close(void) {
    CDAudio_Shutdown();
    if (pack.f) H->close(H->ctx, pack.f);
    if (pack.t) H->mem_free(H->ctx, pack.t);
    memset(&pack, 0, sizeof pack);
}

void quake_pack_open(void (*tell)(int done, int of)) {  /* (without it they come out of the pak, as they always did) */
    enum { CAP = 16384 };
    uint32_t names = 0;
    int total = 0;
    memset(&pack, 0, sizeof pack);
    memset(&job, 0, sizeof job);
    memset(head, 0, sizeof head);
    for (; q2_sound_names[total]; total++) names = (names ^ hash(q2_sound_names[total])) * 16777619u;
    pack.t = H->mem(H->ctx, (size_t)total * sizeof *pack.t);
    if (!pack.t || pack_there(names, total)) return;
    head_t *const h = H->mem(H->ctx, (size_t)total * sizeof *h);
    uint8_t *const in = H->mem(H->ctx, CAP), *const out = H->mem(H->ctx, CAP);
    void *const f = h && in && out ? H->open(H->ctx, PACK_FILE, true) : NULL;
    bool ok = f != NULL;
    uint32_t at = (uint32_t)(sizeof(pack_t) + (size_t)total * sizeof *pack.t);
    for (int i = 0; i < total && ok; i++) {
        uint32_t file;
        const int size = q2_pak_find(q2_sound_names[i], &file);
        memset(&h[i], 0, sizeof h[i]);
        if (size > 0) read_head(file, size, &h[i]);
        const float by = h[i].is == KNOWN ? (float)h[i].rate / RATE : 1;
        pack.t[i] = (snd_thing_t){ hash(q2_sound_names[i]), at, h[i].is == KNOWN ? (int)(h[i].samples / by) : 0, h[i].is == KNOWN && h[i].loop >= 0 ? (int)(h[i].loop / by) : -1 };
        at += (uint32_t)pack.t[i].n;
        tell(i / 4, total + total / 4);
    }
    const pack_t p = { "Q2SP", PACK_VERSION, H->wad_size, names, (uint32_t)total };
    ok = ok && H->write(H->ctx, f, &p, sizeof p) == (int)sizeof p && H->write(H->ctx, f, pack.t, total * (int)sizeof *pack.t) == total * (int)sizeof *pack.t;
    for (int i = 0; i < total && ok; i++) {
        tell(total / 4 + i, total + total / 4);
        ok = H->want(H->ctx) != DOOM_LEAVE && (!pack.t[i].n || pack_put(f, &h[i], pack.t[i].n, in, out, CAP));
    }
    if (f && !H->close(H->ctx, f)) ok = false;          /* (one that is not whole is one that is not there) */
    if (h) H->mem_free(H->ctx, h);
    if (in) H->mem_free(H->ctx, in);
    if (out) H->mem_free(H->ctx, out);
    if (ok) pack_there(names, total);
}

static void pack_look(int i) {          /* is this one in it? */
    const sfx_t *const s = &known_sfx[i];
    char path[MAX_QPATH + 8];
    const char *const name = s->truename ? s->truename : s->name;
    if (head[i].is != KNOWN_NOT || !pack.n || s->name[0] == '*') return;
    if (name[0] == '#') strcpy(path, name + 1);
    else snprintf(path, sizeof path, "sound/%s", name);
    const uint32_t h = hash(path);
    for (int k = 0; k < pack.n; k++) if (pack.t[k].hash == h) {
        head[i] = (head_t){ pack.t[k].n > 0 ? KNOWN : KNOWN_BAD, 1, true, pack.t[k].at, RATE, pack.t[k].n, pack.t[k].loop };
        return;
    }
}

/* ------------------------------------------------------------------ the CD's music
 *
 * The free demo has none. Who owns the game has it: track02.q2m .. beside pak0.pak, made of their own tracks by
 * tools/quake_music.py, 22 kHz, mono, a byte a sample (mu-law). Which one a level has is the level's own word, as on a PC.
 * It comes off the card in the background, a job of at_card's, three seconds ahead; not there: no music. */
#define MUS_RATE  22050u
#define MUS_RING  65536u                /* a power of two */
#define MUS_PIECE 4096u
#define MUS_LEAD  (4 * MUS_PIECE)       /* so much is here before it begins, or goes on after it ran out */
static struct {
    void *f;
    int track, size, at;                /* the one that plays, 0: none; its file, where in it the next piece is */
    uint8_t *ring;
    uint32_t put, got;                  /* atomic: the card's, the sound's */
    uint32_t frac;
    int a, b;                           /* the two it is between */
    bool runs, loops, over;
} mus;

static inline int mulaw(uint8_t u) {
    u = (uint8_t)~u;
    const int v = ((((u & 15) << 3) + 0x84) << (u >> 4 & 7)) - 0x84;
    return u & 0x80 ? -v : v;
}

static void mus_tune(void *ctx, int32_t *to, int n) {   /* doom_snd_t.tune: the sound's task */
    uint32_t got = mus.got;
    const uint32_t put = __atomic_load_n(&mus.put, __ATOMIC_ACQUIRE);
    (void)ctx;
    if (!mus.runs && (put - got >= MUS_LEAD || (mus.over && put != got))) mus.runs = true;
    for (int i = 0; i < n && mus.runs; i++) {
        if (to) to[i] += (mus.a + (((mus.b - mus.a) * (int)(mus.frac >> 4)) >> 12)) >> 4;    /* (as loud as DOOM's chip: level() in doom_snd.c does the rest) */
        mus.frac += (uint32_t)(((uint64_t)MUS_RATE << 16) / DOOM_OPL_HZ);
        if (mus.frac < 65536) continue;
        mus.frac -= 65536;
        mus.a = mus.b;
        if (got == put) { H->tune_dry++; mus.runs = false; mus.a = mus.b = 0; break; }
        mus.b = mulaw(mus.ring[got++ & (MUS_RING - 1)]);
    }
    __atomic_store_n(&mus.got, got, __ATOMIC_RELEASE);
}

static void mus_card(void) {            /* on the other task */
    for (int k = 0; k < 4 && !stopped() && !mus.over; k++) {
        const uint32_t put = mus.put;
        if (MUS_RING - (put - __atomic_load_n(&mus.got, __ATOMIC_ACQUIRE)) < MUS_PIECE) return;
        const uint32_t off = put & (MUS_RING - 1);
        uint32_t n = MUS_PIECE < MUS_RING - off ? MUS_PIECE : MUS_RING - off;
        if (n > (uint32_t)(mus.size - mus.at)) n = (uint32_t)(mus.size - mus.at);
        if (H->read(H->ctx, mus.f, mus.ring + off, (int)n) != (int)n) { mus.over = true; return; }       /* the card is out: silence */
        mus.at += (int)n;
        __atomic_store_n(&mus.put, put + n, __ATOMIC_RELEASE);
        if (mus.at < mus.size) continue;
        mus.at = 0;
        if (!mus.loops || !H->seek(H->ctx, mus.f, 0)) mus.over = true;
    }
}

static bool mus_wants(void) { return mus.f && !mus.over && mus.put - __atomic_load_n(&mus.got, __ATOMIC_ACQUIRE) <= MUS_RING - 2 * MUS_PIECE; }

static void at_card(void *arg) {        /* on the other task */
    static uint8_t in[4096];
    (void)arg;
    if (job.music) {
        mus_card();
        __atomic_store_n(&job.is, 2, __ATOMIC_RELEASE);
        return;
    }
    job.good = true;
    for (int i = 0; i < job.n && !stopped(); i++) read_head(job.file[i], job.size[i], &job.to[i]);
    if (!job.n && job.to[0].ours) {
        for (int at = 0, n; at < job.sc->length && job.good; at += n) {
            n = job.sc->length - at < (int)sizeof in ? job.sc->length - at : (int)sizeof in;
            if (stopped() || !pack_read(job.to[0].at + (uint32_t)at, job.sc->data + at, n)) job.good = false;
        }
    } else if (!job.n) {
        const head_t *const h = &job.to[0];
        const int step = (int)((float)h->rate / RATE * 256), cap = (int)sizeof in / h->width;
        int from = 0, have = 0;
        uint8_t *const out = job.sc->data;
        for (int i = 0, frac = 0; i < job.sc->length && job.good; i++, frac += step) {
            const int s = frac >> 8;
            if (s >= from + have) {
                from = s;
                have = h->samples - from < cap ? h->samples - from : cap;
                if (have < 1 || !card(h->at + (uint32_t)(from * h->width), in, (uint32_t)(have * h->width))) { job.good = false; break; }
            }
            out[i] = (uint8_t)(h->width == 2 ? in[2 * (s - from) + 1] ^ 0x80 : in[s - from]);
        }
    }
    __atomic_store_n(&job.is, 2, __ATOMIC_RELEASE);
}

static void job_done(void) {            /* what it read, taken over */
    if (__atomic_load_n(&job.is, __ATOMIC_ACQUIRE) != 2) return;
    job.is = 0;
    if (job.music) { job.music = false; return; }
    for (int i = 0; i < job.n; i++) if (!stopped()) head[job.who[i]] = job.to[i];
    if (job.n) return;
    sfx_t *const sfx = &known_sfx[job.who[0]];
    if (job.good && !stopped() && !sfx->cache) {
        sfx->cache = job.sc;
        sfx->lastused = ++snd_lru_clock;
        snd_cache_bytes += job.sc->length + (int)sizeof(sfxcache_t);
    } else Z_Free(job.sc);
    if (!job.good && !stopped()) head[job.who[0]].is = KNOWN_BAD;
    job.sc = NULL;
}

void quake_snd_halt(void) {             /* the one at work stops at its next piece */
    __atomic_store_n(&job.stop, true, __ATOMIC_RELEASE);
    while (__atomic_load_n(&job.is, __ATOMIC_ACQUIRE) == 1) H->nap(H->ctx, 1);
}

static void job_drop(void) {            /* other sounds come: what is being read is not wanted any more */
    quake_snd_halt();
    job_done();
    __atomic_store_n(&job.stop, false, __ATOMIC_RELEASE);
}

static bool job_begin(void) {
    job.is = 1;
    if (H->later && H->later(H->ctx, at_card, NULL)) return true;
    job.is = 0;
    return false;
}

int CDAudio_Init(void) { return 0; }
void CDAudio_Update(void) { }
void CDAudio_Activate(qboolean active) { (void)active; }

void CDAudio_Stop(void) {
    if (!mus.track) return;
    if (job.music) job_drop();
    hold(true);
    if (H->snd) H->snd->tune = NULL;
    H->tune_track = 0;
    hold(false);
    if (mus.f) H->close(H->ctx, mus.f);
    uint8_t *const ring = mus.ring;
    memset(&mus, 0, sizeof mus);
    mus.ring = ring;
}

void CDAudio_Shutdown(void) {
    CDAudio_Stop();
    if (mus.ring) H->mem_free(H->ctx, mus.ring);
    mus.ring = NULL;
}

void CDAudio_Play(int track, qboolean looping) {
    char name[24];
    if (track == mus.track || !sound_started || !H->later) return;
    CDAudio_Stop();
    if (track < 2 || track > 99) return;
    mus.track = track;                  /* (one that is not there is not looked for again) */
    if (!mus.ring && !(mus.ring = H->mem(H->ctx, MUS_RING))) return;
    snprintf(name, sizeof name, "track%02d.q2m", track);
    mus.f = H->open(H->ctx, name, false);
    if (!mus.f) return;
    mus.size = H->size(H->ctx, mus.f);
    mus.loops = looping;
    if (mus.size < (int)MUS_LEAD) { mus.over = true; return; }
    hold(true);
    H->snd->mus.volume = 64;            /* DOOM's own, as it comes */
    H->snd->tune = mus_tune;
    H->tune_track = (uint16_t)track;
    hold(false);
}

static bool ask_head(int i) {           /* one more in this job */
    const sfx_t *const s = &known_sfx[i];
    char path[MAX_QPATH + 8];
    const char *const name = s->truename ? s->truename : s->name;
    if (name[0] == '#') strcpy(path, name + 1);
    else snprintf(path, sizeof path, "sound/%s", name);
    const int size = s->name[0] == '*' ? -1 : q2_pak_find(path, &job.file[job.n]);
    if (size < 0) { head[i].is = KNOWN_BAD; return false; }
    job.who[job.n] = i;
    job.size[job.n++] = size;
    return true;
}

static sfxcache_t *room_for(int i) {    /* for its samples; NULL: none, it is not asked for again by itself */
    const head_t *const h = &head[i];
    const int n = (int)(h->samples / ((float)h->rate / RATE));
    if (n < 1) { head[i].is = KNOWN_BAD; return NULL; }
    S_MakeRoom(n + (int)sizeof(sfxcache_t));
    sfxcache_t *sc = Z_TryMallocTop(n + (int)sizeof(sfxcache_t));
    if (!sc) { known_sfx[i].lastused = 1; want[i] = 0; return NULL; }
    sc->length = n;
    sc->loopstart = h->loop < 0 ? -1 : (int)(h->loop / ((float)h->rate / RATE));
    sc->speed = RATE;
    sc->width = 1;
    sc->stereo = 0;
    return sc;
}

static bool ask_samples(int i) {
    const head_t *const h = &head[i];
    sfxcache_t *const sc = room_for(i);
    if (!sc) return false;
    job.n = 0;
    job.who[0] = i;
    job.to[0] = *h;
    job.sc = sc;
    if (job_begin()) return true;
    job.sc = NULL;
    Z_Free(sc);
    return false;
}

static void job_next(void) {
    int best = -1;
    job_done();
    if (job.is) return;
    if (mus_wants()) {                  /* (far less than the card gives: the others have their turn in the next picture) */
        job.music = true;
        job.n = 0;
        if (!job_begin()) job.music = false;
        return;
    }
    for (int i = 0; i < num_sfx; i++) {
        if (!want[i]) continue;
        if (known_sfx[i].cache || !known_sfx[i].name[0] || head[i].is == KNOWN_BAD || cls.realtime - want[i] > 1000) want[i] = 0;
        else if (best < 0 || want[i] > want[best]) best = i;
    }
    if (best >= 0 && head[best].is == KNOWN) { if (ask_samples(best)) return; }
    job.n = 0;
    if (best >= 0 && head[best].is == KNOWN_NOT && ask_head(best)) { job_begin(); return; }
    for (int i = 0; i < num_sfx && job.n < HEADS; i++) if (known_sfx[i].name[0] && head[i].is == KNOWN_NOT) ask_head(i);
    if (job.n) { job_begin(); return; }
    if (snd_cache_bytes > S_CacheBudget() * 3 / 4) return;
    for (int i = 0; i < num_sfx; i++) if (known_sfx[i].name[0] && head[i].is == KNOWN && !known_sfx[i].cache && !known_sfx[i].lastused && (!head[i].ours || head[i].samples <= LONG)) {
        ask_samples(i);
        return;
    }
}

static sfxcache_t *load(sfx_t *sfx) {   /* here and now */
    const int i = (int)(sfx - known_sfx);
    if (sfx->cache || !head[i].ours || head[i].is != KNOWN) return S_LoadSound(sfx);
    sfxcache_t *const sc = room_for(i);
    if (!sc) return NULL;
    if (!pack_read(head[i].at, sc->data, sc->length)) { Z_Free(sc); head[i].is = KNOWN_BAD; return NULL; }
    sfx->cache = sc;
    sfx->lastused = ++snd_lru_clock;
    snd_cache_bytes += sc->length + (int)sizeof(sfxcache_t);
    return sc;
}

static sfxcache_t *have(sfx_t *sfx) {   /* NULL: not yet, it is asked for */
    if (sfx->cache || !H->later) return load(sfx);
    want[sfx - known_sfx] = cls.realtime ? cls.realtime : 1;
    return NULL;
}

static void later(sfx_t *sfx, int ent, int ch, int vol, float mult, qboolean fixed, const vec3_t at, int when) {
    for (int i = 0; i < WAITS; i++) if (!wait_[i].sfx) {
        wait_[i].sfx = sfx, wait_[i].ent = ent, wait_[i].ch = ch, wait_[i].vol = vol, wait_[i].mult = mult;
        wait_[i].fixed = fixed, wait_[i].when = when;
        if (fixed) VectorCopy(at, wait_[i].at);
        return;
    }
}

static void start(sfx_t *sfx, int ent, int ch, int vol, float mult, qboolean fixed, const vec3_t at) {
    const int l = heard(ent, fixed, at, vol, mult);
    if (l < 3) return;
    sfxcache_t *const sc = have(sfx);
    if (!sc && H->later && head[sfx - known_sfx].is != KNOWN_BAD) later(sfx, ent, ch, vol, mult, fixed, at, cls.realtime);
    if (!sc || sc->length < 1) return;
    const int i = pick(ent, ch, l);
    if (i < 0) return;
    begin(i, sfx, sc, l, false);
    v[i].ent = ent, v[i].ch = ch, v[i].vol = vol, v[i].mult = mult, v[i].fixed = fixed;
    if (fixed) VectorCopy(at, v[i].at);
}

qboolean S_IsPlaying(sfx_t *sfx) {
    for (int i = 0; i < VOICES; i++) if (v[i].sfx == sfx) return true;
    return false;
}

void S_Init(void) {
    s_volume = Cvar_Get("s_volume", "0.7", CVAR_ARCHIVE);
    s_loadas8bit = Cvar_Get("s_loadas8bit", "1", 0);
    s_cachesize = Cvar_Get("s_cachesize", "1400", 0);
    dma.speed = RATE;
    dma.channels = 1;
    num_sfx = 0;
    sound_started = H->snd != NULL;
    if (sound_started) H->snd->full = 64;
    S_StopAllSounds();
}

void S_Shutdown(void) {
    job_drop();
    if (sound_started) S_StopAllSounds();
    sound_started = 0;
}

sfx_t *S_FindName(char *name, qboolean create) {
    int i;
    sfx_t *sfx;
    if (!name || !name[0] || strlen(name) >= MAX_QPATH) Com_Error(ERR_FATAL, "S_FindName");
    for (i = 0; i < num_sfx; i++) if (!strcmp(known_sfx[i].name, name)) return &known_sfx[i];
    if (!create) return NULL;
    for (i = 0; i < num_sfx; i++) if (!known_sfx[i].name[0]) break;
    if (i == num_sfx) {
        if (num_sfx == MAX_SFX) Com_Error(ERR_FATAL, "S_FindName: out of sfx_t");
        num_sfx++;
    }
    sfx = &known_sfx[i];
    memset(sfx, 0, sizeof *sfx);
    strcpy(sfx->name, name);
    sfx->registration_sequence = s_registration_sequence;
    memset(&head[i], 0, sizeof head[i]);
    want[i] = 0;
    pack_look(i);
    return sfx;
}

void S_FreeSfxCache(sfx_t *sfx) {
    for (int i = 0; i < VOICES; i++) if (v[i].sfx == sfx) quiet(i);
    snd_cache_bytes -= sfx->cache->length * sfx->cache->width + sizeof(sfxcache_t);
    Z_Free(sfx->cache);
    sfx->cache = NULL;
}

void S_FlushCaches(void) {
    if (!sound_started) return;
    S_StopAllSounds();
    job_drop();
    for (int i = 0; i < num_sfx; i++) {
        if (known_sfx[i].cache) S_FreeSfxCache(&known_sfx[i]);
        known_sfx[i].registration_sequence = 0;
        known_sfx[i].lastused = 0;      /* (another level: none is tried yet) */
    }
}

void S_BeginRegistration(void) {
    s_registration_sequence++;
    s_registering = true;
    S_FlushCaches();
}

struct sfx_s *S_RegisterSexedSound(entity_state_t *ent, char *base);

sfx_t *S_RegisterSound(char *name) {
    if (!sound_started) return NULL;
    if (name[0] == '*' && s_registering) S_RegisterSexedSound(NULL, name);         /* (his own voice: there before he needs it) */
    sfx_t *const sfx = S_FindName(name, true);
    sfx->registration_sequence = s_registration_sequence;
    if (!s_registering) have(sfx);      /* (a voice of his: asked for, it comes while the game goes on) */
    return sfx;
}

void S_EndRegistration(void) {
    job_drop();
    for (int i = 0; i < num_sfx; i++) {
        sfx_t *const sfx = &known_sfx[i];
        if (!sfx->name[0] || sfx->registration_sequence == s_registration_sequence) continue;
        if (sfx->cache) S_FreeSfxCache(sfx);
        if (sfx->truename) Z_Free(sfx->truename);
        memset(sfx, 0, sizeof *sfx);
        memset(&head[i], 0, sizeof head[i]);
        want[i] = 0;
    }
    s_registering = false;
}

/* One of the level's that is not here yet, before it is heard: as a level has loaded (cl_view.c). false: no more, or no
 * room for more. */
qboolean S_LoadOne(void) {
    if (!sound_started || snd_cache_bytes > S_CacheBudget() - 2 * LONG) return false;
    for (int i = 0; i < num_sfx; i++) {
        sfx_t *const sfx = &known_sfx[i];
        if (!sfx->name[0] || sfx->cache || sfx->name[0] == '*' || sfx->lastused || (head[i].ours && head[i].samples > LONG)) continue;
        load(sfx);
        sfx->lastused = 1;              /* tried */
        return true;
    }
    return false;
}

/* A player's own, by his model; all are the one man here. */
struct sfx_s *S_RegisterSexedSound(entity_state_t *ent, char *base) {
    char name[MAX_QPATH];
    (void)ent;
    Com_sprintf(name, sizeof name, "player/male/%s", base + 1);
    return S_RegisterSound(name);
}

void S_StartSound(vec3_t origin, int ent, int ch, sfx_t *sfx, float fvol, float attenuation, float timeofs) {
    if (!sfx) return;
    if (sfx->name[0] == '*') sfx = S_RegisterSexedSound(&cl_entities[ent].current, sfx->name);
    if (!sfx) return;
    vec3_t at;
    if (origin) VectorCopy(origin, at);
    else if (ent == cl.playernum + 1 || cls.state != ca_active) VectorCopy(listener_origin, at);
    else CL_GetEntitySoundOrigin(ent, at);
    quake_feel_sound(sfx->name, ent, at);
    if (!sound_started) return;
    const int vol = (int)(fvol * 255) > 255 ? 255 : (int)(fvol * 255);
    const float mult = attenuation * (attenuation == ATTN_STATIC ? 0.001f : 0.0005f);
    if (timeofs > 0.02f) {
        later(sfx, ent, ch, vol, mult, origin != NULL, at, cls.realtime + (int)(timeofs * 1000));
        return;
    }
    start(sfx, ent, ch, vol, mult, origin != NULL, at);
}

void S_StartLocalSound(char *sound) {
    if (!sound_started) return;
    sfx_t *const sfx = S_RegisterSound(sound);
    if (sfx) start(sfx, cl.playernum + 1, 0, 255, 0, false, listener_origin);
}

void S_StopAllSounds(void) {
    if (H->snd) {
        hold(true);
        for (int i = 0; i < VOICES; i++) doom_snd_stop(H->snd, i);
        hold(false);
    }
    memset(v, 0, sizeof v);
    memset(wait_, 0, sizeof wait_);
}

void S_ClearBuffer(void) { }
void S_RawSamples(int samples, int rate, int width, int channels, byte *data) { (void)samples, (void)rate, (void)width, (void)channels, (void)data; }
void S_Activate(qboolean active) { (void)active; }

static void hums(void) {                /* what entities sound like all the time, each kind once */
    static int ids[MAX_PARSE_ENTITIES];
    const int n = cl.frame.num_entities < MAX_PARSE_ENTITIES ? cl.frame.num_entities : MAX_PARSE_ENTITIES;
    if (cl_paused->value || cls.state != ca_active || !cl.sound_prepped) return;
    for (int i = 0; i < n; i++) ids[i] = cl_parse_entities[(cl.frame.parse_entities + i) & (MAX_PARSE_ENTITIES - 1)].sound;
    for (int i = 0; i < n; i++) {
        if (!ids[i]) continue;
        int total = 0;
        for (int j = n - 1; j >= i; j--) {
            if (ids[j] != ids[i]) continue;
            const entity_state_t *const e = &cl_parse_entities[(cl.frame.parse_entities + j) & (MAX_PARSE_ENTITIES - 1)];
            total += heard(-1, true, e->origin, 255, SOUND_LOOPATTENUATE);
            if (j != i) ids[j] = 0;
        }
        sfx_t *const sfx = cl.sound_precache[ids[i]];
        if (total < 6 || !sfx) continue;
        if (total > 255) total = 255;
        int k = 0;
        while (k < VOICES && !(v[k].loops && v[k].sfx == sfx)) k++;
        if (k == VOICES) {
            sfxcache_t *const sc = have(sfx);
            if (!sc || sc->length < 1) continue;
            k = -1;
            for (int j = 0; j < VOICES - 3; j++) if (!v[j].sfx) { k = j; break; }       /* (three are always left for what happens) */
            if (k < 0) continue;
            begin(k, sfx, sc, total, true);
        }
        v[k].now = total;
        v[k].keeps = true;
    }
}

void S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up) {
    (void)forward, (void)right, (void)up;
    if (!sound_started) return;
    VectorCopy(origin, listener_origin);
    if (cls.disable_screen) return;
    if (H->later) job_next();
    for (int i = 0; i < WAITS; i++) if (wait_[i].sfx && cls.realtime - wait_[i].when >= 0) {
        sfx_t *const sfx = wait_[i].sfx;
        if (!have(sfx) && H->later && head[sfx - known_sfx].is != KNOWN_BAD && cls.realtime - wait_[i].when < LATE) continue;
        wait_[i].sfx = NULL;
        if (sfx->cache) start(sfx, wait_[i].ent, wait_[i].ch, wait_[i].vol, wait_[i].mult, wait_[i].fixed, wait_[i].at);
    }
    for (int i = 0; i < VOICES; i++) {
        if (!v[i].sfx) continue;
        if (v[i].loops) { v[i].keeps = false; continue; }
        if (!doom_snd_on(H->snd, i)) { v[i].sfx = NULL; continue; }
        v[i].now = heard(v[i].ent, v[i].fixed, v[i].at, v[i].vol, v[i].mult);
    }
    hums();
    hold(true);
    for (int i = 0; i < VOICES; i++) if (v[i].sfx) doom_snd_volume(H->snd, i, loud(v[i].now));
    hold(false);
    for (int i = 0; i < VOICES; i++) if (v[i].sfx && v[i].loops && !v[i].keeps) quiet(i);
}

#endif
