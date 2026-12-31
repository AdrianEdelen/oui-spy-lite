/**
 * app_stick_core.h - the pure part of the app stick (app_stick.cpp): to a car radio that runs Android itself the Recon
 * is for a while a write-protected USB stick with one file on it, the phone app, which lies on the microSD card. The
 * stick is made up: its map, its tables and its folder are worked out sector by sector as they are asked for, and only
 * the file's own sectors come off the card. No hardware and no clock: test/host/app_stick_test.cpp runs all of it.
 *
 * It is laid out as a stick from a shop is: one partition on an MBR, FAT32, which every radio reads. Android looks a
 * stick over before it mounts it (fsck_msdos), and one that has something to mend and takes no writes stays shut: so
 * both tables are the same, marked as left in order, and the free count is the true one.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "sd_fmt_core.h"                   /* the numbers' order on a disk (sf_u16, sf_u32, sf_chs, sf_rd32) */

#define AS_SEC      512
#define AS_FILE     "OUI-SPY.apk"          /* the file's name on the stick, whatever it is called on the card */
#define AS_FILE83   "OUI-SPY APK"          /* ... and the short one every FAT file has beside it */
#define AS_VOLUME   "OUI SPY    "          /* the stick's name, 11 characters */
#define AS_PART     2048u                  /* the partition starts 1 MB in */
#define AS_SPC      8u                     /* sectors a cluster: 4 KB */
#define AS_CL_LEAST 66000u                 /* under 65,525 clusters it is FAT16 to all who read it; some over that: 258 MB */
#define AS_MOST     (512u * 1024 * 1024)   /* the biggest file taken */
#define AS_NONE     0xFFFFFFFFu

/* ------------------------------------------------------------ the made-up stick */
typedef struct {
    uint32_t size;                         /* the file's bytes */
    uint32_t need;                         /* clusters it takes: 3 and up, one after the other */
    uint32_t clusters, fat;                /* the stick's, and the sectors of one of its two tables */
    uint32_t fat1, data;                   /* the first table's sector, and the first cluster's (number 2, the folder) */
    uint32_t sectors;                      /* the whole stick's */
    uint32_t serial, when;                 /* its number (another file: another stick to the radio), the file's date */
} as_vol_t;

/* when: sf_when's. False: no file, or one too big. */
static inline bool as_vol(as_vol_t *v, uint32_t size, uint32_t when)
{
    memset(v, 0, sizeof *v);
    if (!size || size > AS_MOST) return false;
    v->size = size;
    v->when = when;
    v->need = (size + AS_SPC * AS_SEC - 1) / (AS_SPC * AS_SEC);
    v->clusters = v->need + 64 > AS_CL_LEAST ? v->need + 64 : AS_CL_LEAST;
    v->fat = (v->clusters + 2 + 127) / 128;
    /* 32 sectors or some more before the tables: the files start on a cluster's line */
    const uint32_t end = AS_PART + 32 + 2 * v->fat;
    v->data = end + (AS_SPC - end % AS_SPC) % AS_SPC;
    v->fat1 = v->data - 2 * v->fat;
    v->sectors = v->data + v->clusters * AS_SPC;
    uint32_t h = 2166136261u;
    const uint32_t k[2] = { size, when };
    for (int i = 0; i < 8; i++) h = (h ^ (uint8_t)(k[i / 4] >> i % 4 * 8)) * 16777619u;
    v->serial = h ? h : 1;
    return true;
}

/* The file's sectors, and which of them the stick's sector `at` is (AS_NONE: none of them). */
static inline uint32_t as_secs(uint32_t size) { return (size + AS_SEC - 1) / AS_SEC; }
static inline uint32_t as_of_file(const as_vol_t *v, uint32_t at)
{
    const uint32_t first = v->data + AS_SPC;
    return at >= first && at - first < as_secs(v->size) ? at - first : AS_NONE;
}

/* What the tables say of cluster i: the next one of its file, the mark of its end, 0 it is free. */
static inline uint32_t as_next(const as_vol_t *v, uint32_t i)
{
    if (i == 0) return 0x0FFFFFF8;
    if (i <= 2) return 0x0FFFFFFF;         /* 1: left in order, no errors; 2: the folder, one cluster */
    if (i - 3 >= v->need) return 0;
    return i - 3 == v->need - 1 ? 0x0FFFFFFF : i + 1;
}

/* A sector of the stick that is none of the file's. */
static inline void as_made(const as_vol_t *v, uint32_t at, uint8_t b[AS_SEC])
{
    memset(b, 0, AS_SEC);
    if (at >= v->fat1 && at < v->data) {                                    /* the tables */
        const uint32_t from = (at - v->fat1) % v->fat * 128;
        for (uint32_t i = 0; i < 128; i++) sf_u32(b, (int)i * 4, from + i < v->clusters + 2 ? as_next(v, from + i) : 0);
        return;
    }
    if (at == v->data) {                                                    /* the folder: the stick's name, the file */
        memcpy(b, AS_VOLUME, 11);
        b[11] = 0x08;
        uint8_t *l = b + 32, *e = b + 64, sum = 0;
        memcpy(e, AS_FILE83, 11);
        for (int i = 0; i < 11; i++) sum = (uint8_t)((sum >> 1 | sum << 7) + e[i]);
        l[0] = 0x41;                                                        /* its long name, the first and last piece of it */
        l[11] = 0x0F;
        l[13] = sum;
        static const uint8_t k_at[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        const int n = (int)sizeof AS_FILE - 1;
        for (int i = 0; i < 13; i++) sf_u16(l, k_at[i], i < n ? (uint8_t)AS_FILE[i] : i == n ? 0 : 0xFFFF);
        e[11] = 0x20;
        sf_u16(e, 14, v->when);                                             /* made, opened, written */
        sf_u16(e, 16, v->when >> 16);
        sf_u16(e, 18, v->when >> 16);
        sf_u16(e, 22, v->when);
        sf_u16(e, 24, v->when >> 16);
        sf_u16(e, 26, 3);
        sf_u32(e, 28, v->size);
        sf_u16(b, 22, v->when);
        sf_u16(b, 24, v->when >> 16);
        return;
    }
    if (at == 0) {                                                          /* the map: one partition, all of the stick */
        sf_u32(b, 440, v->serial);
        sf_chs(b, 447, AS_PART);
        b[450] = 0x0C;                                                      /* FAT32, by sector number */
        sf_chs(b, 451, v->sectors - 1);
        sf_u32(b, 454, AS_PART);
        sf_u32(b, 458, v->sectors - AS_PART);
        b[510] = 0x55;
        b[511] = 0xAA;
        return;
    }
    if (at < AS_PART || at >= AS_PART + 9) return;
    const uint32_t k = (at - AS_PART) % 6;                                  /* the partition's first three sectors, and 6 on again */
    if (k > 2) return;
    b[510] = 0x55;
    b[511] = 0xAA;
    if (k == 1) {                                                           /* how much is free, where to look first */
        sf_u32(b, 0, 0x41615252);
        sf_u32(b, 484, 0x61417272);
        sf_u32(b, 488, v->clusters - 1 - v->need);
        sf_u32(b, 492, 3 + v->need);
    } else if (k == 0) {
        memcpy(b, "\xEB\x58\x90MSDOS5.0", 11);
        sf_u16(b, 11, AS_SEC);
        b[13] = AS_SPC;
        sf_u16(b, 14, v->fat1 - AS_PART);
        b[16] = 2;
        b[21] = 0xF8;
        sf_u16(b, 24, 63);
        sf_u16(b, 26, 255);
        sf_u32(b, 28, AS_PART);
        sf_u32(b, 32, v->sectors - AS_PART);
        sf_u32(b, 36, v->fat);
        sf_u32(b, 44, 2);                                                   /* the folder's cluster */
        sf_u16(b, 48, 1);
        sf_u16(b, 50, 6);
        b[64] = 0x80;
        b[66] = 0x29;
        sf_u32(b, 67, v->serial);
        memcpy(b + 71, AS_VOLUME, 11);
        memcpy(b + 82, "FAT32   ", 8);
        b[90] = 0xEB;                                                       /* (a computer started from it stands still) */
        b[91] = 0xFE;
    }
}

/* --------------------------------------------------------- the file on the card */
/* The file's sectors [at, at + n) lie on the card from lba on. */
typedef struct { uint32_t at, lba, n; } as_run_t;

/* The card's own FAT16 or FAT32, as FatFs has it. */
typedef struct { bool fat32; uint32_t spc, data, fat, fatsecs, entries; } as_card_t;
typedef bool (*as_read_t)(void *ctx, uint32_t lba, uint32_t n, uint8_t *to);

enum { AS_R_READ = 0, AS_R_BROKEN = -1, AS_R_PIECES = -2 };

/* A file's pieces, off the card's table (buf: `secs` sectors of it at a time): how many, at most `most`; AS_R_READ the
 * card does not read, AS_R_BROKEN its chain breaks off or goes nowhere, AS_R_PIECES it is in more pieces than that. */
static inline int as_runs(const as_card_t *c, uint32_t first, uint32_t size, as_read_t rd, void *ctx, uint8_t *buf, uint32_t secs,
                          as_run_t *r, int most)
{
    const uint32_t w = c->fat32 ? 4 : 2, all = as_secs(size);
    uint32_t cl = first, at = 0, got = 0, gotN = 0;
    int n = 0;
    if (!all || !c->spc || !secs) return AS_R_BROKEN;
    for (;;) {
        if (cl < 2 || cl >= c->entries) return AS_R_BROKEN;
        const uint32_t lba = c->data + (cl - 2) * c->spc, k = all - at < c->spc ? all - at : c->spc;
        if (n && r[n - 1].lba + r[n - 1].n == lba) r[n - 1].n += k;
        else if (n == most) return AS_R_PIECES;
        else {
            r[n].at = at;
            r[n].lba = lba;
            r[n++].n = k;
        }
        at += k;
        if (at == all) return n;
        const uint32_t o = cl * w, s = o / AS_SEC;                          /* the cluster after it */
        if (!gotN || s < got || s >= got + gotN) {
            gotN = c->fatsecs > s ? c->fatsecs - s : 0;
            if (gotN > secs) gotN = secs;
            if (!gotN) return AS_R_BROKEN;
            if (!rd(ctx, c->fat + s, gotN, buf)) return AS_R_READ;
            got = s;
        }
        const uint8_t *p = buf + (s - got) * AS_SEC + o % AS_SEC;
        cl = w == 4 ? sf_rd32(p, 0) & 0x0FFFFFFF : (uint32_t)(p[0] | p[1] << 8);
    }
}

/* Where the file's sector `at` is on the card, and how many follow it there. */
static inline uint32_t as_where(const as_run_t *r, int n, uint32_t at, uint32_t *follow)
{
    int lo = 0, hi = n - 1;
    while (lo < hi) {
        const int mid = (lo + hi + 1) / 2;
        if (r[mid].at <= at) lo = mid;
        else hi = mid - 1;
    }
    *follow = r[lo].n - (at - r[lo].at);
    return r[lo].lba + (at - r[lo].at);
}

/* An app file that came onto the card whole: a zip starts with PK and, as an app has no note at its end, ends with the
 * 22 bytes of its list's end. head: its first 4 bytes, tail: its last 22. */
static inline bool as_whole(const uint8_t *head, const uint8_t *tail)
{
    return !memcmp(head, "PK\x03\x04", 4) && !memcmp(tail, "PK\x05\x06", 4) && !tail[20] && !tail[21];
}

/* The file's sectors [at, at + n) as they came off the card: what stands in the last one after the file's last byte is
 * something else's, from before, and does not go out. */
static inline void as_clean(uint32_t size, uint32_t at, uint32_t n, uint8_t *b)
{
    const uint32_t in = size % AS_SEC;
    if (in && n && at + n == as_secs(size)) memset(b + (size_t)n * AS_SEC - (AS_SEC - in), 0, AS_SEC - in);
}

static inline char as_low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* A file that can be the app, by its name (not the ones a Mac puts beside every file, ._ and its name). */
static inline bool as_named(const char *name)
{
    const size_t n = strlen(name);
    if (n < 5 || name[0] == '.') return false;
    for (int i = 0; i < 4; i++)
        if (as_low(name[n - 4 + i]) != ".apk"[i]) return false;
    return true;
}

/* Of two of them, whether it is a: one of ours first (named OUI...), then the later one, then the higher name, the
 * numbers in it taken as numbers (0.2.340 after 0.2.99). */
static inline bool as_better(const char *a, uint32_t aWhen, const char *b, uint32_t bWhen)
{
    const bool ours = as_low(a[0]) == 'o' && as_low(a[1]) == 'u' && as_low(a[2]) == 'i';
    const bool theirs = as_low(b[0]) == 'o' && as_low(b[1]) == 'u' && as_low(b[2]) == 'i';
    if (ours != theirs) return ours;
    if (aWhen != bWhen) return aWhen > bWhen;
    while (*a && *b) {
        if (*a >= '0' && *a <= '9' && *b >= '0' && *b <= '9') {
            uint32_t x = 0, y = 0;
            while (*a >= '0' && *a <= '9') x = x * 10 + (uint32_t)(*a++ - '0');
            while (*b >= '0' && *b <= '9') y = y * 10 + (uint32_t)(*b++ - '0');
            if (x != y) return x > y;
            continue;
        }
        if (as_low(*a) != as_low(*b)) return (uint8_t)as_low(*a) > (uint8_t)as_low(*b);
        a++;
        b++;
    }
    return *a != 0;
}

/* The version in a name (oui-spy-recon-0.2.335.apk: 0.2.335), the last there is; false: none. */
static inline bool as_version(const char *name, char *o, size_t n)
{
    const size_t l = strlen(name) - 4;     /* (one of as_named's: .apk) */
    size_t at = 0, len = 0;
    for (size_t i = 0; i < l; i++) {
        size_t k = i, end = i, dots = 0, some = 0;
        while (k < l && ((name[k] >= '0' && name[k] <= '9') || (name[k] == '.' && k > i))) {
            if (name[k] == '.') dots++;
            else {
                end = k + 1;
                some = dots;
            }
            k++;
        }
        if (some) {
            at = i;
            len = end - i;
        }
        if (k > i) i = k;
    }
    if (!len || len >= n) return false;
    memcpy(o, name + at, len);
    o[len] = 0;
    return true;
}

/* ------------------------------------------------------------- reading ahead */
/* Who reads the stick reads the file from its start to its end: while one piece goes out over USB the next comes off
 * the card. Two pieces in RAM, filled by a task of the card's (work, done) and taken by USB's (take, used), each call
 * under the same lock; nothing here waits. A jump (the list at a zip's end is read first) starts both again there. */
#define AS_AHEAD 64u                       /* sectors a piece: 32 KB */
enum { AS_S_IDLE, AS_S_WANT, AS_S_READY, AS_S_BAD };
typedef struct {
    uint32_t at, n;                        /* what it is to hold: the file's sectors */
    uint8_t st;
    bool busy;                             /* the card's task is writing into it ... */
    uint32_t busyAt;                       /* ... this */
    uint8_t *buf;
} as_slot_t;
typedef struct {
    uint32_t secs;                         /* the file's */
    uint32_t next;                         /* after the last piece asked for */
    as_slot_t s[2];
    uint32_t jumps;
} as_ahead_t;

static inline void as_ahead(as_ahead_t *a, uint32_t size, uint8_t *buf0, uint8_t *buf1)
{
    memset(a, 0, sizeof *a);
    a->secs = as_secs(size);
    a->s[0].buf = buf0;
    a->s[1].buf = buf1;
}

static inline void as__ask(as_ahead_t *a, int k)
{
    as_slot_t *s = &a->s[k];
    s->at = a->next;
    s->n = a->secs - a->next < AS_AHEAD ? a->secs - a->next : AS_AHEAD;
    s->st = s->n ? AS_S_WANT : AS_S_IDLE;
    a->next += s->n;
}

/* The file's sector `at` (one of its own) for USB: AS_T_HAVE it is in a piece, *n sectors of it from *p on; AS_T_WAIT
 * it is on its way; AS_T_BAD the card does not give it (asked for again, it is tried again). */
enum { AS_T_HAVE, AS_T_WAIT, AS_T_BAD };
static inline int as_take(as_ahead_t *a, uint32_t at, const uint8_t **p, uint32_t *n)
{
    for (int k = 0; k < 2; k++) {
        as_slot_t *s = &a->s[k];
        if (s->st == AS_S_IDLE || at < s->at || at - s->at >= s->n) continue;
        if (s->st == AS_S_WANT) return AS_T_WAIT;
        if (s->st == AS_S_BAD) {
            s->st = AS_S_WANT;
            return AS_T_BAD;
        }
        *p = s->buf + (at - s->at) * AS_SEC;
        *n = s->n - (at - s->at);
        return AS_T_HAVE;
    }
    a->jumps++;
    a->next = at;
    const int first = a->s[0].busy ? 1 : 0;                                 /* the one that can be started on now */
    as__ask(a, first);
    as__ask(a, !first);
    return AS_T_WAIT;
}

/* [at, at + n) went out: a piece that is through makes room for the one after the other. True: there is work. */
static inline bool as_used(as_ahead_t *a, uint32_t at, uint32_t n)
{
    for (int k = 0; k < 2; k++) {
        as_slot_t *s = &a->s[k];
        if (s->st != AS_S_READY || at < s->at || at + n != s->at + s->n) continue;
        as__ask(a, k);
        return s->st == AS_S_WANT;
    }
    return false;
}

/* The next piece for the card's task to read, -1: none. It reads a->s[k].busyAt on, *n sectors, into its buf. */
static inline int as_work(as_ahead_t *a, uint32_t *n)
{
    int k = -1;
    for (int i = 0; i < 2; i++)
        if (a->s[i].st == AS_S_WANT && !a->s[i].busy && (k < 0 || a->s[i].at < a->s[k].at)) k = i;
    if (k < 0) return -1;
    a->s[k].busy = true;
    a->s[k].busyAt = a->s[k].at;
    *n = a->s[k].n;
    return k;
}

/* Piece k is read, or not: unless it is to hold something else by now. */
static inline void as_done(as_ahead_t *a, int k, bool ok)
{
    as_slot_t *s = &a->s[k];
    s->busy = false;
    if (s->st == AS_S_WANT && s->at == s->busyAt) s->st = ok ? AS_S_READY : AS_S_BAD;
}

/* ------------------------------------------------------- how much has gone out */
/* The file in pieces of 32 KB, each once: whoever opens it looks at its ends first, and some read it twice. A piece
 * has gone once its last sector has. */
typedef struct {
    uint32_t secs, all, n;
    uint8_t bit[AS_MOST / (AS_AHEAD * AS_SEC) / 8];
} as_gone_t;

static inline void as_gone(as_gone_t *g, uint32_t size)
{
    memset(g, 0, sizeof *g);
    g->secs = as_secs(size);
    g->all = (g->secs + AS_AHEAD - 1) / AS_AHEAD;
}
static inline void as_went(as_gone_t *g, uint32_t at, uint32_t n)
{
    for (uint32_t i = at / AS_AHEAD; i < g->all && i * AS_AHEAD < at + n; i++) {
        const uint32_t last = (i + 1) * AS_AHEAD < g->secs ? (i + 1) * AS_AHEAD - 1 : g->secs - 1;
        if (last < at || last >= at + n || g->bit[i / 8] >> i % 8 & 1) continue;
        g->bit[i / 8] |= (uint8_t)(1 << i % 8);
        g->n++;
    }
}

/* ------------------------------------------------------------------- the screen */
enum {
    AS_LOOK,                               /* the card comes up */
    AS_NOCARD, AS_NOFAT, AS_NOAPP, AS_TORN, AS_PIECES, AS_CARDBAD, AS_NOUSB,   /* no stick: why */
    AS_PLUG,                               /* ready, nothing on the port */
    AS_OPEN,                               /* a radio has it, its user is to open the file */
    AS_COPY, AS_HALT,                      /* it is copied; it was, and nothing has been read for a while */
    AS_DONE,                               /* all of it has gone out */
};
#define AS_LITTLE   4u                     /* % of the file: so much is read for its name and its picture alone */
#define AS_HALT_MS  6000u

/* Once there is a stick: a radio is on the port (host), so much has gone out, the last of it idle ms ago. bad: what the
 * radio asked for last did not come off the card. */
static inline int as_state(bool host, bool bad, const as_gone_t *g, uint32_t idle)
{
    if (g->n == g->all) return AS_DONE;
    if (bad) return AS_CARDBAD;
    if (!host) return AS_PLUG;
    if (sf_pct(g->n, g->all) < AS_LITTLE) return AS_OPEN;
    return idle < AS_HALT_MS ? AS_COPY : AS_HALT;
}

/* Over by itself, a button aside: the Recon is the Recon again. host: a radio is on the port; away: how long none has
 * been (since the stick began, when none ever was); idle: since it last read (the same); up: since the start; out: it
 * was told to go (eject), read nothing since. */
#define AS_WHY_MS    60000u                /* no stick, or the card gave out: why, for so long */
#define AS_WAIT_MS  300000u                /* nothing on the port, or no more */
#define AS_LAST_MS   60000u                /* all of it read and then nothing: it is installed, or stays copied */
#define AS_OUT_MS     3000u                /* pulled out with all of it read; told to go */
#define AS_TOP_MS  1800000u                /* whatever there is, half an hour */
static inline bool as_over(int st, bool host, bool out, uint32_t away, uint32_t idle, uint32_t up)
{
    if (up >= AS_TOP_MS) return true;
    if (st < AS_PLUG) return st != AS_LOOK && idle >= AS_WHY_MS;
    if (out) return idle >= AS_OUT_MS;
    if (host) return st == AS_DONE && idle >= AS_LAST_MS;
    return away >= (st == AS_DONE ? AS_OUT_MS : AS_WAIT_MS);
}

/* What the screen says: two short lines at most for someone at a car radio, then what is to be done. */
static inline const char *as_say(int st)
{
    switch (st) {
    case AS_LOOK: return "LOOKING AT THE CARD";
    case AS_NOCARD: return "NO CARD IN THE RECON";
    case AS_NOFAT: return "THE CARD IS NOT FAT32";
    case AS_NOAPP: return "NO APP FILE ON THE CARD";
    case AS_TORN: return "THE APP FILE IS CUT SHORT";
    case AS_PIECES: return "THE APP FILE IS IN TOO MANY PIECES";
    case AS_CARDBAD: return "THE CARD DOES NOT READ";
    case AS_NOUSB: return "USB DID NOT START";
    case AS_PLUG: return "PLUG INTO THE RADIO'S USB";
    case AS_OPEN: return "ON THE RADIO OPEN OUI-SPY.APK";
    case AS_COPY: return "THE RADIO IS COPYING IT";
    case AS_HALT: return "THE RADIO STOPPED READING";
    case AS_DONE: return "COPIED. TAP INSTALL ON THE RADIO";
    default: return "";
    }
}
