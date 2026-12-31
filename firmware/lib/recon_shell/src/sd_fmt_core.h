/**
 * sd_fmt_core.h - the pure part of formatting a microSD card on the Recon (sd_fmt.cpp): how a card of a size
 * is laid out, the sectors that say so, what is on a card now, and the words for it. No hardware and no clock:
 * test/host/sd_fmt_test.cpp runs all of it.
 *
 * What this firmware's FatFs reads (it is built without exFAT and without GUID partition maps): FAT32, in one
 * partition, on an MBR. Laid out as the SD Association's own formatter does it, and sector for sector as the
 * phone app does it (app/lib/data/card_format.dart): the partition starts 4 MB in and the files on a 4 MB
 * line, in step with the blocks a card is made of.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SF_SEC      512                    /* bytes a sector: every SD card's, over SPI */
#define SF_LINE     8192u                  /* 4 MB in sectors: the partition starts there */
#define SF_LEAST    131072u                /* 64 MB: a smaller card is none for FAT32 */
#define SF_CL_LEAST (65525u + 16)          /* with fewer clusters it is FAT16 to all who read it */
#define SF_TAIL     34u                    /* a GUID map keeps its second copy in a card's last 33 sectors */
#define SF_PUTS     10                     /* the sectors that have something in them (sf_put) */
#define SF_NAME     "RECON      "          /* the card's name, 11 characters */

/* Why a card was not formatted. */
enum {
    SF_E_OK, SF_E_NONE, SF_E_PULLED, SF_E_OTHER, SF_E_SMALL, SF_E_BIG, SF_E_LOCKED, SF_E_WORN, SF_E_QUIET,
    SF_E_MEMORY, SF_E_MOUNT, SF_E_N
};

/* ---------------------------------------------------------------- layout */
typedef struct {
    uint32_t sectors;                      /* the card's */
    uint32_t spc;                          /* sectors a cluster */
    uint32_t fat1, fat;                    /* the first of the two tables, and the sectors of one */
    uint32_t data;                         /* the files' first sector: the top folder's cluster, number 2 */
    uint32_t clusters;
    uint32_t head, tail;                   /* [0, head) and [tail, sectors) are cleared first */
} sf_layout_t;

/* Where everything goes on a card of so many sectors: SF_E_OK, SF_E_SMALL or SF_E_BIG (past 2 TB: an MBR
 * counts sectors in 32 bits). 32 KB a cluster, the most every FAT32 reader takes: a big file then takes the
 * fewest steps to find its way in. Less on a card too small for that many. */
static inline int sf_layout(uint64_t sectors, sf_layout_t *l)
{
    if (sectors < SF_LEAST) return SF_E_SMALL;
    if (sectors > 0xFFFFFFFFull) return SF_E_BIG;
    const uint32_t n = (uint32_t)sectors;
    for (uint32_t spc = 64;; spc /= 2) {
        const uint32_t fat = ((n - SF_LINE - 32) / spc + 2 + 127) / 128;    /* 4 bytes a cluster */
        const uint32_t end = SF_LINE + 32 + 2 * fat;                        /* the least: 32 sectors before the tables */
        const uint32_t data = end + (SF_LINE - end % SF_LINE) % SF_LINE;
        l->sectors = n;
        l->spc = spc;
        l->fat = fat;
        l->fat1 = data - 2 * fat;
        l->data = data;
        l->clusters = (n - data) / spc;
        l->head = data + spc;
        l->tail = l->head > n - SF_TAIL ? l->head : n - SF_TAIL;
        if (l->clusters >= SF_CL_LEAST || spc == 1) return SF_E_OK;
    }
}

/* Sectors to clear, in all. */
static inline uint32_t sf_clear(const sf_layout_t *l) { return l->head + (l->sectors - l->tail); }

/* The next n (at most `most`) sectors to clear when `done` are: where they start. */
static inline uint32_t sf_clear_at(const sf_layout_t *l, uint32_t done, uint32_t most, uint32_t *n)
{
    const bool tail = done >= l->head;
    const uint32_t at = tail ? l->tail + (done - l->head) : done, end = tail ? l->sectors : l->head;
    *n = end - at < most ? end - at : most;
    return at;
}

/* --------------------------------------------------------------- sectors */
static inline void sf_u16(uint8_t *b, int at, uint32_t v)
{
    b[at] = (uint8_t)v;
    b[at + 1] = (uint8_t)(v >> 8);
}
static inline void sf_u32(uint8_t *b, int at, uint32_t v)
{
    sf_u16(b, at, v);
    sf_u16(b, at + 2, v >> 16);
}
static inline uint32_t sf_rd32(const uint8_t *b, int at)
{
    return b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
}

/* Cylinder, head and sector, as the MBR has them beside the number that counts. */
static inline void sf_chs(uint8_t *b, int at, uint32_t sector)
{
    const uint32_t c = sector / (255 * 63), h = sector / 63 % 255, s = sector % 63 + 1;
    const bool far = c > 1023;
    b[at] = far ? 0xFE : (uint8_t)h;
    b[at + 1] = far ? 0xFF : (uint8_t)(s | (c >> 2 & 0xC0));
    b[at + 2] = far ? 0xFF : (uint8_t)c;
}

/* A moment as FAT keeps it: the date in the high half, the time in the low one. */
static inline uint32_t sf_when(int year, int mon, int day, int hour, int min, int sec)
{
    if (year < 1980 || year > 2107) return 1u << 21 | 1u << 16;             /* no clock yet: FAT's first day */
    return (uint32_t)(year - 1980) << 25 | (uint32_t)mon << 21 | (uint32_t)day << 16 | (uint32_t)hour << 11 |
           (uint32_t)min << 5 | (uint32_t)sec / 2;
}

/* The i-th sector with something in it, in the order they are written once the rest is clear, and where it
 * goes: the top folder (the card's name), the heads of the two tables, the partition's spare first sectors,
 * its own, and the map last: until the very end there is nothing on the card for anyone to open, and one cut
 * off half way is simply formatted again. `serial` is the card's number, `when` sf_when's. */
static inline void sf_put(const sf_layout_t *l, int i, uint32_t serial, uint32_t when, uint32_t *at, uint8_t b[SF_SEC])
{
    memset(b, 0, SF_SEC);
    if (i == 0) {
        *at = l->data;
        memcpy(b, SF_NAME, 11);
        b[11] = 0x08;                                                       /* this entry is the card's name */
        sf_u16(b, 22, when);
        sf_u16(b, 24, when >> 16);
        return;
    }
    if (i <= 2) {
        *at = l->fat1 + (i == 2 ? l->fat : 0);
        sf_u32(b, 0, 0x0FFFFFF8);
        sf_u32(b, 4, 0x0FFFFFFF);
        sf_u32(b, 8, 0x0FFFFFFF);                                           /* the top folder: one cluster */
        return;
    }
    b[510] = 0x55;
    b[511] = 0xAA;
    if (i == SF_PUTS - 1) {                                                 /* the map: one partition, all of the card */
        *at = 0;
        sf_u32(b, 440, serial);
        sf_chs(b, 447, SF_LINE);
        b[450] = 0x0C;                                                      /* FAT32, by sector number */
        sf_chs(b, 451, l->sectors - 1);
        sf_u32(b, 454, SF_LINE);
        sf_u32(b, 458, l->sectors - SF_LINE);
        return;
    }
    const int k = 2 - (i - 3) % 3;                                          /* third, second, first; the spare ones first */
    *at = SF_LINE + (i < 6 ? 6 : 0) + (uint32_t)k;
    if (k == 1) {                                                           /* how much is free, where to look first */
        sf_u32(b, 0, 0x41615252);
        sf_u32(b, 484, 0x61417272);
        sf_u32(b, 488, l->clusters - 1);
        sf_u32(b, 492, 3);
    } else if (k == 0) {
        memcpy(b, "\xEB\x58\x90MSDOS5.0", 11);
        sf_u16(b, 11, SF_SEC);
        b[13] = (uint8_t)l->spc;
        sf_u16(b, 14, l->fat1 - SF_LINE);
        b[16] = 2;
        b[21] = 0xF8;
        sf_u16(b, 24, 63);
        sf_u16(b, 26, 255);
        sf_u32(b, 28, SF_LINE);
        sf_u32(b, 32, l->sectors - SF_LINE);
        sf_u32(b, 36, l->fat);
        sf_u32(b, 44, 2);                                                   /* the top folder's cluster */
        sf_u16(b, 48, 1);
        sf_u16(b, 50, 6);
        b[64] = 0x80;
        b[66] = 0x29;
        sf_u32(b, 67, serial);
        memcpy(b + 71, SF_NAME, 11);
        memcpy(b + 82, "FAT32   ", 8);
        b[90] = 0xEB;                                                       /* (a computer started from it stands still) */
        b[91] = 0xFE;
    }
}

/* ------------------------------------------------------- what is on it now */
enum { SF_ON_NOTHING, SF_ON_FAT32, SF_ON_FAT, SF_ON_EXFAT, SF_ON_NTFS, SF_ON_MAC, SF_ON_LINUX, SF_ON_OTHER };

static inline bool sf_signed(const uint8_t *b) { return b[510] == 0x55 && b[511] == 0xAA; }

/* A partition's kind, by its first sector and its third (NULL: not read). */
static inline int sf_kind(const uint8_t *b, const uint8_t *third)
{
    if (!memcmp(b + 3, "EXFAT   ", 8)) return SF_ON_EXFAT;
    if (!memcmp(b + 3, "NTFS    ", 8)) return SF_ON_NTFS;
    if (sf_signed(b) && !memcmp(b + 82, "FAT32", 5)) return SF_ON_FAT32;
    if (sf_signed(b) && !memcmp(b + 54, "FAT", 3)) return SF_ON_FAT;
    if (!memcmp(b + 32, "NXSB", 4)) return SF_ON_MAC;
    if (third && third[0] == 'H' && (third[1] == '+' || third[1] == 'X')) return SF_ON_MAC;
    if (third && third[56] == 0x53 && third[57] == 0xEF) return SF_ON_LINUX;
    for (int i = 0; i < SF_SEC; i++)
        if (b[i] || (third && third[i])) return SF_ON_OTHER;
    return SF_ON_NOTHING;
}

/* The first partition a card's first sector names, its kind in *type (0xEE: the map is a GUID one, its list in
 * the third sector: sf_gpt_part); 0: none. */
static inline uint32_t sf_mbr_part(const uint8_t *b, uint8_t *type)
{
    *type = 0;
    if (!sf_signed(b)) return 0;
    for (int i = 446; i < 510; i += 16) {
        const uint32_t at = sf_rd32(b, i + 8);
        if ((b[i] & 0x7F) || !b[i + 4] || !at) continue;
        *type = b[i + 4];
        return at;
    }
    return 0;
}

/* The same of a GUID map, from the first sector of its list: a Mac puts a small partition of its own before the
 * one with the files, so that one is taken only when it is alone. */
static inline uint32_t sf_gpt_part(const uint8_t *e)
{
    static const uint8_t k_efi[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                                       0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B };
    static const uint8_t k_none[16] = { 0 };
    uint32_t efi = 0;
    for (int i = 0; i + 128 <= SF_SEC; i += 128) {
        const uint32_t at = sf_rd32(e, i + 32);
        if (!memcmp(e + i, k_none, 16) || !at || sf_rd32(e, i + 36)) continue;
        if (memcmp(e + i, k_efi, 16)) return at;
        if (!efi) efi = at;
    }
    return efi;
}

/* ----------------------------------------------------------------- words */
/* The screen's words are in lines of at most 11 characters, two of them, under a button's label at size 2
 * (FAILED: takes the third); the console's are sentences. */
static inline const char *sf_on_word(int on)
{
    static const char *const k[] = { "NOTHING", "FAT32", "FAT16", "EXFAT", "NTFS", "MAC FILES", "LINUX FILES", "UNKNOWN" };
    return on >= 0 && on <= SF_ON_OTHER ? k[on] : "";
}
static inline const char *sf_why(int e)
{
    static const char *const k[SF_E_N] = {
        "DONE", "NO CARD IN", "CARD PULLED OUT", "ANOTHER CARD IS IN", "CARD TOO SMALL", "CARD TOO BIG",
        "CARD IS READ ONLY", "CARD IS WORN OUT", "CARD WENT QUIET", "NO MEMORY FREE", "CARD DOES NOT MOUNT",
    };
    return e >= 0 && e < SF_E_N ? k[e] : "";
}
static inline const char *sf_why_line(int e)
{
    static const char *const k[SF_E_N] = {
        "done", "no card in the slot", "the card was pulled out", "another card is in now than the one that was shown",
        "the card is too small (64 MB at least)", "the card is too big (2 TB at most)",
        "the card takes no writes: it is write protected, or worn out",
        "the card does not keep what is written to it: it is worn out", "the card stopped answering",
        "no memory free", "formatted, but the card does not mount",
    };
    return e >= 0 && e < SF_E_N ? k[e] : "";
}

/* A card's size as it is printed on it: 63.9 thousand million bytes are a 64 GB card. */
static inline void sf_size_text(char *o, size_t n, uint64_t bytes)
{
    if (bytes < 950000000ull) {
        snprintf(o, n, "%u MB", (unsigned)((bytes + 500000) / 1000000));
        return;
    }
    const unsigned gb = (unsigned)((bytes + 500000000ull) / 1000000000ull);
    if (gb < 1000) {
        snprintf(o, n, "%u GB", gb);
        return;
    }
    const unsigned tb10 = (unsigned)((bytes + 50000000000ull) / 100000000000ull);
    if (tb10 % 10) snprintf(o, n, "%u.%u TB", tb10 / 10, tb10 % 10);
    else snprintf(o, n, "%u TB", tb10 / 10);
}

static inline unsigned sf_pct(uint32_t done, uint32_t all)
{
    return !all ? 0 : done >= all ? 100 : (unsigned)((uint64_t)done * 100 / all);
}

/* What is left, in whole seconds, by how long it took so far; 0: too early to say. */
static inline uint32_t sf_left_s(uint32_t done, uint32_t all, uint32_t ms)
{
    if (!done || done >= all || ms < 1000) return 0;
    return (uint32_t)(((uint64_t)(all - done) * ms / done + 999) / 1000);
}
static inline void sf_left_text(char *o, size_t n, uint32_t s)
{
    if (!s) snprintf(o, n, "-");
    else if (s < 100) snprintf(o, n, "%u S", (unsigned)s);
    else snprintf(o, n, "%u MIN", (unsigned)((s + 59) / 60));
}
