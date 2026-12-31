/**
 * quake_shelf.c - the spare slot of the flash as a shelf (doom_host_t's slot .. slot_write). On it lies what Quake 2
 * reads and never writes, used there in place, so that it takes no memory:
 *
 *   0          a word of what is there (head_t)
 *   4096 ..    the models, their skins and the walls of all the levels: once, as long as the slot stays ours
 *   then       the level that is played: its light, its sight, its corners (q2_shelf_keep)
 *
 * An update of the firmware uses the slot too: then the word is gone, and all of it is laid out again, from the card.
 * What is written is compared first: the same level once more writes nothing.
 */
#if defined(RB_QUAKE) && RB_QUAKE

#define Q2_PLAT_ITSELF
#include "quake_int.h"

#define SECTOR 4096u
#define BLOCK  65536u
#define ALIGN(x) (((x) + 15u) & ~15u)

typedef struct {
    char is[4];                     /* "Q2SH" */
    uint32_t version, pak, size;    /* the pak's size and first hash: which game */
    uint32_t count, dir, level;     /* the entries, where they are, where the level's part begins */
    uint32_t slot;                  /* its size, then */
} head_t;
#define VERSION 1u

typedef struct { uint32_t hash, at, size; } thing_t;

static struct {
    uint32_t level, at;             /* the level's part: from, and how far it is laid out */
    uint32_t mark;                  /* ... where what is drawn of it begins */
    bool laid;
    uint32_t dirty;                 /* up to here the flash is erased */
    uint8_t *b;                     /* a sector being put together */
    const thing_t *dir;
    int count;
    uint32_t wrote, erased;         /* for the console */
    bool failed;
} S;

static uint32_t hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint32_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s)) * 16777619u;
    return h;
}

/* ------------------------------------------------------------------ a writer, upward, sector by sector */

/* The sector at `at`, whole: what is there already stays. Whatever is written past it is lost. */
static bool sector(uint32_t at) {
    if (S.failed) return false;
    if (at >= S.dirty && !memcmp(H->slot + at, S.b, SECTOR)) return true;
    if (at >= S.dirty) {
        const uint32_t n = at % BLOCK || at + BLOCK > H->slot_size ? SECTOR : BLOCK;
        if (!H->slot_erase(H->ctx, at, n)) return !(S.failed = true);
        S.dirty = at + n;
        S.erased += n;
    }
    if (!H->slot_write(H->ctx, at, S.b, SECTOR) || memcmp(H->slot + at, S.b, SECTOR)) return !(S.failed = true);
    S.wrote += SECTOR;
    return true;
}

/* n bytes at `at`, right behind the last ones: full sectors go out, the rest waits in S.b. */
static bool put(uint32_t at, const void *p, uint32_t n) {
    const uint8_t *from = p;
    while (n) {
        const uint32_t in = at % SECTOR;
        uint32_t k = SECTOR - in;
        if (k > n) k = n;
        if (from) memcpy(S.b + in, from, k), from += k;
        else memset(S.b + in, 0, k);
        at += k, n -= k;
        if (!(at % SECTOR) && !sector(at - SECTOR)) return false;
    }
    return true;
}

static bool flush(uint32_t *at) {
    const uint32_t in = *at % SECTOR;
    return !in || (put(*at, NULL, SECTOR - in) && ((*at += SECTOR - in), true));
}

/* ------------------------------------------------------------------ the level's part */

void q2_shelf_level(int part) {
    if (part == Q2_SHELF_WALK) S.at = S.level, S.dirty = 0;
    else if (part == Q2_SHELF_WALKED) S.mark = S.at, S.laid = false;
    else {
        S.at = S.mark;
        if (S.laid) S.dirty = 0;                        /* the same once more: over what lies there */
        S.laid = true;
    }
}

const void *q2_shelf_keep(const void *p, int n) {
    if (!S.b || S.failed || n <= 0 || S.at + ALIGN((uint32_t)n) + SECTOR > H->slot_size) return NULL;
    uint32_t at = S.at;
    const uint8_t *const there = H->slot + at;
    if (!put(at, p, (uint32_t)n)) return NULL;
    at += (uint32_t)n;
    if (!flush(&at)) return NULL;                       /* each one on sectors of its own: the next one erases none of it */
    S.at = at;
    return there;
}

extern void *Q_Arena_AllocTop(int size);
extern void FS_ReadAt(FILE *f, int base, int ofs, void *buf, int len);

void *q2_shelf_lump(FILE *f, int at, int count, int in, int out, q2_part_t fn, int *held) {
    static uint32_t from[1024], to[1024];               /* a piece, and what is made of it */
    const int n = count * out;
    int each = (int)sizeof from / in;
    if (each > (int)sizeof to / out) each = (int)sizeof to / out;
    uint8_t *here = NULL;
    const uint32_t start = S.at;
    if (held) *held = 0;
    for (;;) {
        const bool shelf = !here && S.b && !S.failed && n > 0 && start + ALIGN((uint32_t)n) + SECTOR <= H->slot_size;
        if (!shelf && !here) {
            here = Q_Arena_AllocTop(n);
            if (!here) return NULL;
            if (held) *held = 1;
        }
        uint32_t lies = start;
        bool ok = true;
        for (int i = 0; i < count && ok; i += each) {
            const int k = count - i < each ? count - i : each;
            FS_ReadAt(f, 0, at + i * in, from, k * in);
            if (fn) fn(from, to, i, k);
            const void *const made = fn ? to : from;
            if (here) memcpy(here + i * out, made, (size_t)(k * out));
            else ok = put(lies, made, (uint32_t)(k * out)), lies += (uint32_t)(k * out);
        }
        if (here) return here;
        if (ok && flush(&lies)) {
            S.at = lies;
            return (void *)(uintptr_t)(H->slot + start);
        }
    }
}

/* ------------------------------------------------------------------ models, skins, walls */

const void *QG_FindAsset(const char *name, int *size) {
    const uint32_t h = hash(name);
    int lo = 0, hi = S.count - 1;
    while (lo <= hi) {
        const int i = (lo + hi) / 2;
        if (S.dir[i].hash == h) {
            if (size) *size = (int)S.dir[i].size;
            return H->slot + S.dir[i].at;
        }
        if (S.dir[i].hash < h) lo = i + 1;
        else hi = i - 1;
    }
    return NULL;
}

extern const char *const q2_shelf_names[];              /* quake_names.c: what the three levels use */

static uint32_t i32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t i16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static bool ends(const char *s, const char *e) { const size_t n = strlen(s), k = strlen(e); return n > k && !strcmp(s + n - k, e); }

/* A picture as it is used: width, height, see-through or not, its halving; then its points. half: every second one
 * of every second row. A .pcx's runs go over the ends of its rows as the original reads them. */
static uint32_t skin(const uint8_t *d, uint32_t n, uint8_t *out, uint32_t cap, int half) {
    if (n < 128 || d[0] != 10 || d[1] != 5 || d[2] != 1 || d[3] != 8) return 0;
    const uint32_t w = i16(d + 8) + 1, h = i16(d + 10) + 1, ow = w >> half, oh = h >> half;
    if (w > 640 || h > 480 || 8 + ow * oh > cap) return 0;
    out[0] = (uint8_t)ow, out[1] = (uint8_t)(ow >> 8), out[2] = (uint8_t)oh, out[3] = (uint8_t)(oh >> 8);
    out[4] = 0, out[5] = (uint8_t)half, out[6] = out[7] = 0;
    uint8_t *const o = out + 8;
    memset(o, 0, ow * oh);
    uint32_t at = 128;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w;) {
            uint8_t v = at < n ? d[at++] : 0;
            int run = 1;
            if ((v & 0xc0) == 0xc0) run = v & 0x3f, v = at < n ? d[at++] : 0;
            for (; run; run--, x++) {
                const uint32_t i = y * w + x, px = i % w, py = i / w;
                if (py < h && !(half && ((px | py) & 1)) && (px >> half) < ow && (py >> half) < oh) o[(py >> half) * ow + (px >> half)] = v;
            }
        }
    for (uint32_t i = 0; i < ow * oh; i++) if (o[i] == 255) { out[4] = 1; break; }
    return 8 + ow * oh;
}

/* A model without its OpenGL half. */
static uint32_t model(const uint8_t *d, uint32_t n, uint8_t *out, uint32_t cap) {
    if (n < 68 || memcmp(d, "IDP2", 4)) return 0;
    const uint32_t gl = i32(d + 60);
    const uint32_t keep = gl >= 68 && gl <= n ? gl : n;
    if (keep > cap) return 0;
    memcpy(out, d, keep);
    if (keep == gl) {
        memset(out + 36, 0, 4);
        for (int i = 0; i < 4; i++) out[64 + i] = (uint8_t)(gl >> i * 8);
    }
    return keep;
}

/* A wall from its second size on, the one it is drawn with at most (r_image.c's minmip 1), with its head. */
static uint32_t wall(const uint8_t *d, uint32_t n, uint8_t *out, uint32_t cap) {
    if (n < 100) return 0;
    const uint32_t w = i32(d + 32), h = i32(d + 36), at = i32(d + 44), size = w * h / 4 + w * h / 16 + w * h / 64;
    if (at > n || size > n - at || 8 + size > cap || w > 1024 || h > 1024) return 0;
    const uint8_t head[8] = { (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), 0, 1, 0, 0 };
    memcpy(out, head, 8);
    memcpy(out + 8, d + at, size);
    return 8 + size;
}

static int by_hash(const void *a, const void *b) {
    const uint32_t x = ((const thing_t *)a)->hash, y = ((const thing_t *)b)->hash;
    return x < y ? -1 : x > y;
}

static bool ours(uint32_t pak) {
    const head_t *h = (const head_t *)(const void *)H->slot;
    return !memcmp(h->is, "Q2SH", 4) && h->version == VERSION && h->pak == pak && h->size == H->wad_size && h->slot == H->slot_size &&
           h->count < 1000 && h->dir < H->slot_size && h->level < H->slot_size && h->level >= h->dir + h->count * sizeof(thing_t);
}

int quake_shelf_open(void (*tell)(int done, int of)) {
    memset(&S, 0, sizeof S);
    if (!H->slot || H->slot_size < 64 * 1024) return DOOM_FAILED;
    S.b = H->mem(H->ctx, SECTOR);
    if (!S.b) return DOOM_FAILED;
    uint32_t first = 0;
    int total = 0;
    for (; q2_shelf_names[total]; total++) first = (first ^ hash(q2_shelf_names[total])) * 16777619u;
    if (!ours(first)) {
        int rc = DOOM_FAILED;
        uint32_t most = 0;
        for (int i = 0; i < total; i++) {
            const char *n = q2_shelf_names[i] + (q2_shelf_names[i][0] == '/');
            const int k = q2_pak_find(n, NULL);
            if (k < 0) { snprintf(H->why, sizeof H->why, "%s is not in pak0.pak", n); return DOOM_FAILED; }
            if ((uint32_t)k > most) most = (uint32_t)k;
        }
        const uint32_t cap = 320u * 240u > most ? 320u * 240u : most;
        uint8_t *const d = H->mem(H->ctx, most), *const o = H->mem(H->ctx, cap);
        thing_t *const t = H->mem(H->ctx, (size_t)total * sizeof *t);
        if (d && o && t) {
            S.dirty = 0;
            memset(S.b, 0, SECTOR);
            uint32_t at = SECTOR;
            rc = H->slot_erase(H->ctx, 0, SECTOR) ? DOOM_LEFT : DOOM_FAILED;         /* (until it is whole it is nothing) */
            S.dirty = SECTOR;
            for (int i = 0; i < total && rc == DOOM_LEFT; i++) {
                const bool half = q2_shelf_names[i][0] == '/';
                const char *n = q2_shelf_names[i] + half;
                uint32_t from;
                const uint32_t k = (uint32_t)q2_pak_find(n, &from);
                if (tell) tell(i, total);
                if (H->want(H->ctx) == DOOM_LEAVE) { rc = DOOM_QUIT; break; }
                if (!q2_pak_read(from, d, k)) { rc = DOOM_FAILED; break; }
                const uint32_t m = ends(n, ".md2") ? model(d, k, o, cap) : ends(n, ".pcx") ? skin(d, k, o, cap, half) : wall(d, k, o, cap);
                if (!m || at + m + SECTOR > H->slot_size || !put(at, o, m)) {
                    snprintf(H->why, sizeof H->why, "%s would not go to the flash", n);
                    rc = DOOM_FAILED;
                    break;
                }
                t[i] = (thing_t){ hash(n), at, m };
                at += m;
                const uint32_t pad = ALIGN(at) - at;
                if (pad && !put(at, NULL, pad)) rc = DOOM_FAILED;
                at += pad;
            }
            if (rc == DOOM_LEFT) {
                qsort(t, (size_t)total, sizeof *t, by_hash);
                head_t h = { "Q2SH", VERSION, first, H->wad_size, (uint32_t)total, at, 0, (uint32_t)H->slot_size };
                rc = DOOM_FAILED;
                if (put(at, t, (uint32_t)total * sizeof *t)) {
                    at += (uint32_t)total * (uint32_t)sizeof *t;
                    if (flush(&at)) {
                        h.level = (at + BLOCK - 1) / BLOCK * BLOCK;
                        memset(S.b, 0, SECTOR);
                        memcpy(S.b, &h, sizeof h);
                        if (H->slot_write(H->ctx, 0, S.b, SECTOR) && ours(first)) rc = DOOM_LEFT;
                    }
                }
            }
        } else H->no_memory = true;
        if (d) H->mem_free(H->ctx, d);
        if (o) H->mem_free(H->ctx, o);
        if (t) H->mem_free(H->ctx, t);
        if (rc != DOOM_LEFT) return rc;
    }
    const head_t *h = (const head_t *)(const void *)H->slot;
    S.dir = (const thing_t *)(const void *)(H->slot + h->dir);
    S.count = (int)h->count;
    S.level = S.mark = h->level;
    q2_shelf_level(Q2_SHELF_WALK);
    return DOOM_LEFT;
}

void quake_shelf_close(void) {
    if (S.b) H->mem_free(H->ctx, S.b);
    memset(&S, 0, sizeof S);
}

void quake_shelf_is(uint32_t *models, uint32_t *level, uint32_t *wrote) { *models = S.level, *level = S.at - S.level, *wrote = S.wrote; }

#endif
