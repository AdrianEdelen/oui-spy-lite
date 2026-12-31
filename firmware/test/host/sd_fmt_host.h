// sd_fmt_host.h - a card for FORMAT CARD's tests (sd_fmt_test.cpp, sd_fmt_card_test.cpp): its sectors, and what FatFs
// makes of them (the rules of ff.c's find_volume and check_fs, written again here).
#pragma once
#include "sd_fmt_core.h"

#include <array>
#include <map>

typedef std::array<uint8_t, SF_SEC> Sector;

/* A card: the sectors that are not all zero. */
struct Card {
    uint32_t n;
    std::map<uint32_t, Sector> s;
    Sector get(uint32_t at) const
    {
        auto i = s.find(at);
        return i == s.end() ? Sector{} : i->second;
    }
    void put(uint32_t at, const uint8_t *b)
    {
        Sector x;
        memcpy(x.data(), b, SF_SEC);
        if (x == Sector{}) s.erase(at);
        else s[at] = x;
    }
    void clear(uint32_t at, uint32_t k) { s.erase(s.lower_bound(at), s.lower_bound((uint64_t)at + k > 0xFFFFFFFFull ? 0xFFFFFFFFu : at + k)); }
};

static uint32_t rd16(const uint8_t *b, int at) { return b[at] | (uint32_t)b[at + 1] << 8; }

/* ------------------------------------------------------- what FatFs does */
/* R0.13c as the firmware has it (no exFAT, no GUID maps, FSInfo trusted): the volume on a card, or why none. */
struct Vol {
    int fmt = 0;                           /* 32, 16, 12; 0: none */
    const char *why = "";
    uint32_t vol, fat, fsize, data, dir, spc, clusters, freeN, next;
};
static int check_fs(const Sector &b)       /* 0 FAT, 2 not, 3 not even a signature */
{
    if (rd16(b.data(), 510) != 0xAA55) return 3;
    if (b[0] == 0xE9 || b[0] == 0xEB || b[0] == 0xE8) {
        if (!memcmp(&b[54], "FAT", 3)) return 0;
        if (!memcmp(&b[82], "FAT32", 5)) return 0;
    }
    return 2;
}
static Vol ff_mount(const Card &c)
{
    Vol v;
    uint32_t at = 0;
    Sector b = c.get(0);
    int f = check_fs(b);
    if (f == 2) {                          /* a map: the first of its four that has a file system */
        uint32_t br[4];
        const Sector m = b;
        for (int i = 0; i < 4; i++) br[i] = m[446 + i * 16 + 4] ? sf_rd32(m.data(), 446 + i * 16 + 8) : 0;
        for (int i = 0; i < 4 && f >= 2; i++)
            if (br[i]) b = c.get(at = br[i]), f = check_fs(b);
    }
    if (f >= 2) { v.why = "no FAT"; return v; }
    const uint8_t *p = b.data();
    if (rd16(p, 11) != SF_SEC) { v.why = "sector size"; return v; }
    v.fsize = rd16(p, 22) ? rd16(p, 22) : sf_rd32(p, 36);
    const uint32_t nf = p[16];
    if (nf != 1 && nf != 2) { v.why = "tables"; return v; }
    v.spc = p[13];
    if (!v.spc || (v.spc & (v.spc - 1))) { v.why = "cluster size"; return v; }
    const uint32_t root = rd16(p, 17);
    if (root % 16) { v.why = "root entries"; return v; }
    const uint32_t tot = rd16(p, 19) ? rd16(p, 19) : sf_rd32(p, 32), rsv = rd16(p, 14);
    if (!rsv) { v.why = "reserved"; return v; }
    const uint32_t sys = rsv + v.fsize * nf + root / 16;
    if (tot < sys) { v.why = "too small for its tables"; return v; }
    v.clusters = (tot - sys) / v.spc;
    if (!v.clusters) { v.why = "no cluster"; return v; }
    const int fmt = v.clusters <= 0xFF5 ? 12 : v.clusters <= 0xFFF5 ? 16 : v.clusters <= 0x0FFFFFF5 ? 32 : 0;
    if (!fmt) { v.why = "too many clusters"; return v; }
    v.vol = at;
    v.fat = at + rsv;
    v.data = at + sys;
    if (fmt == 32) {
        if (rd16(p, 42)) { v.why = "a FAT32 of another version"; return v; }
        if (root) { v.why = "root entries on a FAT32"; return v; }
        v.dir = sf_rd32(p, 44);
        if (v.fsize < ((v.clusters + 2) * 4 + 511) / 512) { v.why = "a table too short"; return v; }
        v.freeN = v.next = 0xFFFFFFFF;
        const Sector i = c.get(at + 1);
        if (rd16(p, 48) == 1 && rd16(i.data(), 510) == 0xAA55 && sf_rd32(i.data(), 0) == 0x41615252 &&
            sf_rd32(i.data(), 484) == 0x61417272) {
            v.freeN = sf_rd32(i.data(), 488);
            v.next = sf_rd32(i.data(), 492);
        }
    } else if (!root) { v.why = "no root entries"; return v; }
    v.fmt = fmt;
    return v;
}
