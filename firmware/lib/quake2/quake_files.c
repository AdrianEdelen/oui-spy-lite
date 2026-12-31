/**
 * quake_files.c - the engine's files: pak0.pak through the host's wad_read, its own (saves, settings) through the
 * host's open .. close. The pak's directory is kept as 12 bytes a file: a hash of the name, where, how long.
 */
#if defined(RB_QUAKE) && RB_QUAKE

#define Q2_PLAT_ITSELF
#include "quake_int.h"

#define BUF 2048

struct q2_file {
    struct q2_file *next;               /* all that are open: s_open */
    void *f;                            /* the host's; NULL: in the pak */
    uint32_t base, size, at;
    bool w, bad;
    uint32_t from;                      /* what b holds, from where */
    int n;                              /* ... so much; writing: not yet given out */
    uint8_t b[BUF];
};

typedef struct { uint32_t hash, at, size; } entry_t;

static entry_t *s_dir;
static int s_files;
static q2_file_t *s_open;

static uint32_t hash(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        int c = *s;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c == '\\') c = '/';
        h = (h ^ (uint32_t)c) * 16777619u;
    }
    return h;
}

bool q2_pak_read(uint32_t at, void *to, uint32_t n) {
    { void quake_match_alive(void); static uint8_t k; if (!(++k & 31)) quake_match_alive(); }       /* (a level that loads keeps the radio) */
    if (at > H->wad_size || n > H->wad_size - at || !H->wad_read(H->ctx, at, to, n)) {
        H->card_failed = true;
        return false;
    }
    H->reads++;
    H->read_bytes += n;
    return true;
}

static uint32_t u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool quake_files_open(void) {
    uint8_t b[64 * 8];
    if (!q2_pak_read(0, b, 12)) return false;
    const uint32_t at = u32(b + 4), len = u32(b + 8);
    if (memcmp(b, "PACK", 4) || at > H->wad_size || len > H->wad_size - at || len / 64 > 4096) return false;
    s_files = (int)(len / 64);
    s_dir = H->mem(H->ctx, (size_t)s_files * sizeof *s_dir);
    if (!s_dir) { H->no_memory = true; return false; }
    for (int i = 0; i < s_files; i += 8) {
        const int n = s_files - i < 8 ? s_files - i : 8;
        if (!q2_pak_read(at + (uint32_t)i * 64, b, (uint32_t)n * 64)) return false;
        for (int k = 0; k < n; k++) {
            uint8_t *e = b + k * 64;
            e[55] = 0;
            s_dir[i + k] = (entry_t){ hash((char *)e), u32(e + 56), u32(e + 60) };
        }
    }
    return true;
}

void quake_files_close(void) {                        /* (a level left in the middle, or the title, leaves some open) */
    while (s_open) {
        s_open->w = false;
        q2_fclose(s_open);
    }
    if (s_dir) H->mem_free(H->ctx, s_dir);
    s_dir = NULL;
    s_files = 0;
}

int q2_pak_find(const char *name, uint32_t *at) {
    const uint32_t h = hash(name);
    for (int i = 0; i < s_files; i++) if (s_dir[i].hash == h) { if (at) *at = s_dir[i].at; return (int)s_dir[i].size; }
    return -1;
}

/* The game's own lie in one folder of the host's, so a path becomes a name: "./baseq2/save/save0/demo1.sv2" is
 * "save0.demo1.sv2". */
static void own_name(const char *path, char *out, size_t cap) {
    const char *p = strstr(path, "/save/");
    if (p) p += 6;
    else {
        p = strrchr(path, '/');
        p = p ? p + 1 : path;
    }
    size_t n = 0;
    for (; *p && n + 1 < cap; p++) out[n++] = *p == '/' ? '.' : *p;
    out[n] = 0;
}

q2_file_t *q2_fopen(const char *path, const char *how) {
    const bool w = how[0] == 'w';
    uint32_t at = 0;
    int size;
    void *f = NULL;
    if (!strncmp(path, "pak:", 4)) {
        size = q2_pak_find(path + 4, &at);
        if (w || size < 0) return NULL;
    } else {
        char name[48];
        own_name(path, name, sizeof name);
        f = H->open(H->ctx, name, w);
        if (!f) return NULL;
        size = w ? 0 : H->size(H->ctx, f);
        if (!w && size <= 0) { H->close(H->ctx, f); return NULL; }            /* an empty one is one that was removed */
    }
    q2_file_t *o = H->mem(H->ctx, sizeof *o);
    if (!o) { if (f) H->close(H->ctx, f); return NULL; }
    o->next = s_open, s_open = o;
    o->f = f, o->base = at, o->size = (uint32_t)size, o->at = 0, o->w = w, o->bad = false, o->from = 0, o->n = 0;
    return o;
}

static void out(q2_file_t *f) {
    if (f->n && H->write(H->ctx, f->f, f->b, f->n) != f->n) f->bad = true;
    f->n = 0;
}

int q2_fclose(q2_file_t *f) {
    if (!f) return 0;
    if (f->w) out(f);
    bool ok = !f->bad;
    if (f->f && !H->close(H->ctx, f->f)) ok = false;
    if (f->w && !ok) H->save_failed = true;
    for (q2_file_t **p = &s_open; *p; p = &(*p)->next) if (*p == f) { *p = f->next; break; }
    H->mem_free(H->ctx, f);
    return ok ? 0 : -1;
}

static bool in(q2_file_t *f, uint32_t at, void *to, uint32_t n) {
    if (!f->f) return q2_pak_read(f->base + at, to, n);
    return H->seek(H->ctx, f->f, (int)at) && H->read(H->ctx, f->f, to, (int)n) == (int)n;
}

size_t q2_fread(void *to, size_t size, size_t count, q2_file_t *f) {
    if (!f || f->w || !size) return 0;
    uint32_t want = (uint32_t)(size * count), left = f->size - f->at;
    if (want > left) want = left - left % (uint32_t)size;
    uint8_t *p = to;
    for (uint32_t n = want; n;) {
        if (f->at >= f->from && f->at < f->from + (uint32_t)f->n) {
            uint32_t k = f->from + (uint32_t)f->n - f->at;
            if (k > n) k = n;
            memcpy(p, f->b + (f->at - f->from), k);
            p += k, f->at += k, n -= k;
        } else if (n >= BUF) {                          /* a big piece straight to where it goes */
            const uint32_t k = n - n % 512;
            if (!in(f, f->at, p, k)) return 0;
            p += k, f->at += k, n -= k;
        } else {
            const uint32_t k = f->size - f->at < BUF ? f->size - f->at : BUF;
            f->n = 0;
            if (!in(f, f->at, f->b, k)) return 0;
            f->from = f->at, f->n = (int)k;
        }
    }
    return want / size;
}

size_t q2_fwrite(const void *from, size_t size, size_t count, q2_file_t *f) {
    if (!f || !f->w) return 0;
    const uint8_t *p = from;
    for (size_t n = size * count; n;) {
        size_t k = BUF - (size_t)f->n;
        if (k > n) k = n;
        memcpy(f->b + f->n, p, k);
        f->n += (int)k, p += k, n -= k;
        if (f->n == BUF) out(f);
    }
    f->at += (uint32_t)(size * count);
    return count;
}

int q2_fseek(q2_file_t *f, long off, int whence) {
    if (!f || f->w) return -1;
    const long to = whence == SEEK_SET ? off : whence == SEEK_CUR ? (long)f->at + off : (long)f->size + off;
    if (to < 0 || to > (long)f->size) return -1;
    f->at = (uint32_t)to;
    return 0;
}

long q2_ftell(q2_file_t *f) { return f ? (long)f->at : -1; }

/* The host has no way to take a file away: an empty one counts as none. */
int q2_remove(const char *path) {
    char name[48];
    own_name(path, name, sizeof name);
    void *f = H->open(H->ctx, name, false);
    if (!f) return -1;
    const int size = H->size(H->ctx, f);
    H->close(H->ctx, f);
    if (size <= 0) return -1;
    f = H->open(H->ctx, name, true);
    return f && H->close(H->ctx, f) ? 0 : -1;
}

int q2_fprintf(q2_file_t *f, const char *fmt, ...) {
    char b[256];
    va_list v;
    va_start(v, fmt);
    vsnprintf(b, sizeof b, fmt, v);
    va_end(v);
    return f && f->w ? (int)q2_fwrite(b, 1, strlen(b), f) : 0;
}

#endif
