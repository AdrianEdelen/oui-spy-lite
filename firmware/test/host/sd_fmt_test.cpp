// sd_fmt_test.cpp - FORMAT CARD's pure part (lib/recon_shell/src/sd_fmt_core.h): where everything goes on a card of
// any size (64 MB to 2 TB), checked by the rules FatFs mounts a card by (written again here, from ff.c's check_fs and
// find_volume) and by what the map packs count on (4 MB lines); what is cleared and in which order the ten sectors go
// on, over a card that was exFAT, a Mac's or FAT32 with files, cut off after every step: nothing to open until the
// last one, and a whole card after it; what is on a card before (the SD Association's exFAT, GUID maps, no map at all,
// a camera's FAT16, a blank one, noise); and the words: a card's size as it is printed on it, each reason in the lines
// its button has.
//
//   test/host/run_tests.sh
#include "sd_fmt_host.h"

#include <stdlib.h>

#include <set>
#include <string>
#include <vector>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            if (fails < 60) {                                              \
                printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);     \
                printf(__VA_ARGS__);                                       \
                printf("\n");                                              \
            }                                                              \
        }                                                                  \
    } while (0)

/* ------------------------------------------------------------- the format */
static const uint32_t SERIAL = 0x1A2B3C4D;

/* What sd_fmt.cpp does to a card, stopped after `steps` of them: the mark, the clearing, the ten. */
static bool format(Card &c, uint32_t when, int steps = 1 << 20, uint32_t most = 16)
{
    sf_layout_t l;
    if (sf_layout(c.n, &l)) return false;
    uint8_t b[SF_SEC];
    if (steps-- <= 0) return true;
    for (int i = 0; i < SF_SEC; i += 4) sf_u32(b, i, SERIAL);
    c.put(0, b);
    for (uint32_t done = 0, n; done < sf_clear(&l); done += n) {
        const uint32_t at = sf_clear_at(&l, done, most, &n);
        if (steps-- <= 0) return true;
        c.clear(at, n);
    }
    for (int i = 0; i < SF_PUTS; i++) {
        uint32_t at;
        if (steps-- <= 0) return true;
        sf_put(&l, i, SERIAL, when, &at, b);
        c.put(at, b);
    }
    return true;
}

static uint32_t rnd(void)
{
    static uint64_t s = 0x9E3779B97F4A7C15ull;
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    return (uint32_t)(s >> 16);
}

static void sizes(void)
{
    /* what a card of a size gets: sectors a cluster */
    static const struct { uint64_t sectors; uint32_t spc; } k[] = {
        { 131072, 1 }, { 250000, 2 }, { 1953125, 16 }, { 3906250, 32 }, { 7812500, 64 }, { 15523840, 64 },
        { 31116288, 64 }, { 62333952, 64 }, { 124735488, 64 }, { 249737216, 64 }, { 1000215216, 64 },
        { 2000409264, 64 }, { 3907029168ull, 64 }, { 0xFFFFFFFFull, 64 },
    };
    for (const auto &e : k) {
        sf_layout_t l;
        CHECK(sf_layout(e.sectors, &l) == SF_E_OK, "%llu", (unsigned long long)e.sectors);
        CHECK(l.spc == e.spc, "%llu sectors: %u a cluster, not %u", (unsigned long long)e.sectors, l.spc, e.spc);
    }
    sf_layout_t l;
    CHECK(sf_layout(0, &l) == SF_E_SMALL, "none");
    CHECK(sf_layout(131071, &l) == SF_E_SMALL, "a sector short of 64 MB");
    CHECK(sf_layout(0x100000000ull, &l) == SF_E_BIG, "a sector past 2 TB");

    std::vector<uint64_t> all = { 131072, 131073, 0xFFFFFFFFull, 0xFFFFFFFEull };
    for (uint32_t spc = 1; spc <= 64; spc *= 2)        /* around each place the cluster's size changes */
        for (int d = -40; d <= 40; d++) all.push_back((uint64_t)SF_CL_LEAST * spc + 2 * SF_LINE + d * (int64_t)spc);
    for (int i = 0; i < 20000; i++) {
        const uint64_t n = (uint64_t)(rnd() >> rnd() % 15);
        all.push_back(n < 131072 ? n + 131072 : n);
    }
    for (uint64_t n : all) {
        if (n < 131072 || n > 0xFFFFFFFFull) continue;
        CHECK(sf_layout(n, &l) == SF_E_OK, "%llu", (unsigned long long)n);
        const char *bad = "";
        if (l.sectors != n) bad = "sectors";
        if (l.spc & (l.spc - 1) || l.spc > 64) bad = "a cluster";
        if (l.data % SF_LINE) bad = "the files are not on a 4 MB line";
        if (l.fat1 < SF_LINE + 32 || l.fat1 - SF_LINE > 65535) bad = "the reserved sectors";
        if (l.fat1 + 2 * l.fat != l.data) bad = "the tables end where the files start";
        if ((uint64_t)l.fat * 128 < (uint64_t)l.clusters + 2) bad = "a table too short";
        if ((uint64_t)l.data + (uint64_t)l.clusters * l.spc > n) bad = "past the end";
        if (n - l.data - (uint64_t)l.clusters * l.spc >= l.spc) bad = "room left for a cluster";
        if (l.clusters < 65525 + 10 || l.clusters > 0x0FFFFFF5 - 10) bad = "not FAT32 by its clusters";
        if (l.spc < 64) {                              /* no bigger cluster had enough of them */
            const uint32_t spc = l.spc * 2;
            if ((n - l.data) / spc > SF_CL_LEAST + SF_LINE) bad = "a bigger cluster would do";
        }
        if (l.head != l.data + l.spc || l.tail < l.head || l.tail > n || (l.tail > l.head && n - l.tail != SF_TAIL)) bad = "what is cleared";
        CHECK(!*bad, "%llu sectors: %s", (unsigned long long)n, bad);
    }

    /* every sector of the two ends once, in order, whatever a write takes */
    for (uint32_t most : { 1u, 7u, 16u, 2048u, 100000u })
        for (uint32_t n : { 131072u, 200001u, 7812500u }) {
            sf_layout(n, &l);
            uint32_t want = 0, done = 0;
            bool ok = true;
            while (done < sf_clear(&l)) {
                uint32_t k;
                const uint32_t at = sf_clear_at(&l, done, most, &k);
                if (want == l.head) want = l.tail;
                ok = ok && at == want && k && k <= most && (at >= l.head ? at + k <= n : at + k <= l.head);
                want = at + k;
                done += k;
            }
            CHECK(ok && done == sf_clear(&l) && want == n, "%u at a time of %u", most, n);
        }
}

/* ------------------------------------------------------------ a card before */
static uint32_t mac_at(const Card &c) { return c.n > 1000000 ? 411648 : 65536; }   /* past a Mac's own partition */
static void gpt(Card &c, bool mac)
{
    static const uint8_t efi[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B };
    static const uint8_t data[16] = { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 };
    uint8_t b[SF_SEC] = {};
    b[450] = 0xEE;
    sf_u32(b, 454, 1);
    sf_u32(b, 458, c.n - 1);
    b[510] = 0x55, b[511] = 0xAA;
    c.put(0, b);
    uint8_t h[SF_SEC] = {}, e[SF_SEC] = {};
    memcpy(h, "EFI PART", 8);
    sf_u32(h, 72, 2);
    if (mac) {
        memcpy(e, efi, 16);
        sf_u32(e, 32, 40);
        sf_u32(e, 40, mac_at(c) - 2049);
    }
    memcpy(e + (mac ? 128 : 0), data, 16);
    sf_u32(e, (mac ? 128 : 0) + 32, mac ? mac_at(c) : 2048);
    c.put(1, h), c.put(2, e);
    c.put(c.n - 1, h), c.put(c.n - 33, e);
}
static void boot_of(Card &c, uint32_t at, const char *name)
{
    uint8_t b[SF_SEC] = { 0xEB, 0x76, 0x90 };
    memcpy(b + 3, name, 8);
    b[510] = 0x55, b[511] = 0xAA;
    c.put(at, b);
}
/* exFAT as the SD Association has it on a new card: an MBR, the partition 16 MB in */
static void exfat(Card &c)
{
    uint8_t b[SF_SEC] = {};
    b[450] = 0x07;
    sf_u32(b, 454, 32768);
    sf_u32(b, 458, c.n - 32768);
    b[510] = 0x55, b[511] = 0xAA;
    c.put(0, b);
    boot_of(c, 32768, "EXFAT   ");
    boot_of(c, 32768 + 12, "EXFAT   ");
}
/* FAT32 with no map (a "superfloppy"), as some readers leave one */
static void whole(Card &c)
{
    uint8_t b[SF_SEC] = { 0xEB, 0x58, 0x90 };
    memcpy(b + 3, "mkfs.fat", 8);
    sf_u16(b, 11, 512);
    b[13] = 64;
    sf_u16(b, 14, 32);
    b[16] = 2;
    sf_u32(b, 32, c.n);
    sf_u32(b, 36, c.n / 64 / 128 + 1);
    sf_u32(b, 44, 2);
    memcpy(b + 82, "FAT32   ", 8);
    for (int i = 446; i < 510; i++) b[i] = (uint8_t)(i * 7);    /* (its starting code lies where a map has its list) */
    b[510] = 0x55, b[511] = 0xAA;
    c.put(0, b);
}
static void noise(Card &c)
{
    uint8_t b[SF_SEC];
    for (int k = 0; k < 400; k++) {
        for (uint8_t &x : b) x = (uint8_t)rnd();
        c.put(k < 200 ? (uint32_t)k : rnd() % c.n, b);
    }
}

/* sd_fmt.cpp's sniff, on a Card */
static int sniff(const Card &c)
{
    const Sector a = c.get(0);
    uint8_t type;
    uint32_t at = sf_mbr_part(a.data(), &type);
    const int w = sf_kind(a.data(), NULL);
    if (w != SF_ON_OTHER && w != SF_ON_NOTHING) return w;
    if (type == 0xEE) at = sf_gpt_part(c.get(2).data());
    if (!at) return sf_kind(a.data(), c.get(2).data());
    return at >= c.n ? SF_ON_OTHER : sf_kind(c.get(at).data(), c.get(at + 2).data());
}

static void layouts(void)
{
    const uint32_t when = sf_when(2026, 12, 12, 14, 33, 20);
    typedef void (*Before)(Card &);
    static const struct { const char *name; Before f; int on; } k_before[] = {
        { "blank", [](Card &) {}, SF_ON_NOTHING },
        { "exFAT", exfat, SF_ON_EXFAT },
        { "exFAT on a GUID map", [](Card &c) { gpt(c, true); boot_of(c, mac_at(c), "EXFAT   "); }, SF_ON_EXFAT },
        { "FAT32 with no map", whole, SF_ON_FAT32 },
        { "noise", noise, SF_ON_OTHER },
        { "formatted here before", [](Card &c) { format(c, 0); uint8_t b[SF_SEC]; memset(b, 0x5A, SF_SEC);
                                                  sf_layout_t l; sf_layout(c.n, &l); c.put(l.data + 1, b); c.put(l.fat1 + 1, b); }, SF_ON_FAT32 },
    };
    for (uint32_t n : { 131072u, 1953125u, 7812500u, 124735488u, 1000215216u, 0xFFFFFFFFu })
        for (const auto &w : k_before) {
            sf_layout_t l;
            sf_layout(n, &l);
            Card c = { n, {} };
            w.f(c);
            CHECK(sniff(c) == w.on, "%u sectors, %s: %s", n, w.name, sf_on_word(sniff(c)));
            format(c, when, 1 << 30, 2048);
            const Vol v = ff_mount(c);
            CHECK(v.fmt == 32, "%u sectors, %s: FAT%d (%s)", n, w.name, v.fmt, v.why);
            CHECK(v.vol == SF_LINE && v.data == l.data && v.fat == l.fat1 && v.spc == l.spc && v.clusters == l.clusters && v.dir == 2,
                  "%u sectors, %s: what FatFs finds is what was meant", n, w.name);
            CHECK(v.freeN == l.clusters - 1 && v.next == 3, "%u sectors: %u free of %u", n, v.freeN, l.clusters);
            CHECK(sniff(c) == SF_ON_FAT32, "%u sectors, %s: %s", n, w.name, sf_on_word(sniff(c)));
            /* nothing else on it in the tables, the top folder or the end of the card */
            std::set<uint32_t> has;
            for (const auto &e : c.s)
                if (e.first < l.head || e.first >= l.tail) has.insert(e.first);
            const std::set<uint32_t> want = { 0, SF_LINE, SF_LINE + 1, SF_LINE + 2, SF_LINE + 6, SF_LINE + 7, SF_LINE + 8,
                                              l.fat1, l.fat1 + l.fat, l.data };
            CHECK(has == want && want.size() == SF_PUTS, "%u sectors, %s: %zu sectors with something in them", n, w.name, has.size());
            CHECK(c.get(SF_LINE) == c.get(SF_LINE + 6) && c.get(SF_LINE + 1) == c.get(SF_LINE + 7) &&
                  c.get(SF_LINE + 2) == c.get(SF_LINE + 8) && c.get(l.fat1) == c.get(l.fat1 + l.fat), "%u sectors: the spares", n);
            CHECK(c.s.lower_bound(n - 33) == c.s.end(), "%u sectors, %s: a GUID map's second copy is gone", n, w.name);
            const Sector t = c.get(l.data), m = c.get(0), b = c.get(SF_LINE), f = c.get(l.fat1);
            CHECK(sf_rd32(f.data(), 0) == 0x0FFFFFF8 && sf_rd32(f.data(), 4) == 0x0FFFFFFF && sf_rd32(f.data(), 8) == 0x0FFFFFFF,
                  "the table: its two own entries, the top folder's one cluster");
            CHECK(!memcmp(&t[0], "RECON      ", 11) && t[11] == 8 && !t[32], "the card's name in the top folder");
            CHECK(sf_rd32(t.data(), 22) == when, "named when: %08x", sf_rd32(t.data(), 22));
            CHECK(!memcmp(&b[71], "RECON      ", 11) && sf_rd32(b.data(), 67) == SERIAL && sf_rd32(m.data(), 440) == SERIAL, "its name and number");
            CHECK(m[446] == 0 && m[450] == 0x0C && sf_rd32(m.data(), 454) == SF_LINE && sf_rd32(m.data(), 458) == n - SF_LINE, "the map");
            CHECK(sf_rd32(b.data(), 28) == SF_LINE && sf_rd32(b.data(), 32) == n - SF_LINE, "the partition's own numbers");
            for (int i = 462; i < 510; i++) CHECK(!m[i], "one partition and no other");
        }

    /* cut off after each step: nothing for anyone to open until the last, and a second format makes it whole */
    for (const auto &w : k_before) {
        const uint32_t n = 131072;
        sf_layout_t l;
        sf_layout(n, &l);
        int steps = 1 + SF_PUTS;
        for (uint32_t d = 0, k; d < sf_clear(&l); d += k, steps++) sf_clear_at(&l, d, 2048, &k);
        for (int s = 0; s <= steps; s++) {
            Card c = { n, {} };
            w.f(c);
            format(c, when, s, 2048);
            const Vol v = ff_mount(c);
            if (s == steps) CHECK(v.fmt == 32, "%s: whole after %d steps (%s)", w.name, s, v.why);
            else if (s) CHECK(!v.fmt, "%s: FAT%d after %d of %d steps", w.name, v.fmt, s, steps);
            if (s == 0 || s == steps) continue;
            CHECK(sniff(c) == (s == 1 ? SF_ON_OTHER : SF_ON_NOTHING), "%s: %s after %d steps", w.name, sf_on_word(sniff(c)), s);
            format(c, when);
            CHECK(ff_mount(c).fmt == 32, "%s: formatted again after %d steps", w.name, s);
        }
    }

    /* cylinder, head and sector: the map's first, and one too far for them */
    uint8_t b[4];
    sf_chs(b, 0, 8192);
    CHECK(b[0] == 130 && b[1] == 3 && b[2] == 0, "sector 8192: %d %d %d", b[0], b[1], b[2]);
    sf_chs(b, 0, 300 * 255 * 63 + 5 * 63 + 7);
    CHECK(b[0] == 5 && b[1] == (8 | (300 >> 2 & 0xC0)) && b[2] == (300 & 0xFF), "cylinder 300: %d %d %d", b[0], b[1], b[2]);
    sf_chs(b, 0, 1024 * 255 * 63);
    CHECK(b[0] == 0xFE && b[1] == 0xFF && b[2] == 0xFF, "past cylinder 1023");
    CHECK(sf_when(2026, 12, 12, 14, 33, 20) == ((46u << 9 | 12 << 5 | 12) << 16 | (14 << 11 | 33 << 5 | 10)), "a moment");
    CHECK(sf_when(1970, 1, 1, 0, 0, 0) == 0x00210000 && sf_when(2108, 1, 1, 0, 0, 0) == 0x00210000, "no clock: FAT's first day");
}

/* --------------------------------------------------------- what is on a card */
static void kinds(void)
{
    const uint32_t n = 62333952;
    const struct { const char *name; int on; void (*f)(Card &); } k[] = {
        { "a new 64 GB card", SF_ON_EXFAT, exfat },
        { "a GUID map, FAT32 after the Mac's own partition", SF_ON_FAT32, [](Card &c) { gpt(c, true); Card d = { c.n, {} }; whole(d); c.put(mac_at(c), d.get(0).data()); } },
        { "a GUID map with one partition", SF_ON_EXFAT, [](Card &c) { gpt(c, false); boot_of(c, 2048, "EXFAT   "); } },
        { "an NTFS stick's way", SF_ON_NTFS, [](Card &c) { exfat(c); boot_of(c, 32768, "NTFS    "); } },
        { "APFS", SF_ON_MAC, [](Card &c) { gpt(c, true); uint8_t b[SF_SEC] = {}; memcpy(b + 32, "NXSB", 4); c.put(mac_at(c), b); } },
        { "a Mac's older kind", SF_ON_MAC, [](Card &c) { gpt(c, true); uint8_t b[SF_SEC] = { 'H', '+', 0, 4 }; c.put(mac_at(c) + 2, b); } },
        { "Linux", SF_ON_LINUX, [](Card &c) { exfat(c); c.s.erase(32768); uint8_t b[SF_SEC] = {}; b[56] = 0x53, b[57] = 0xEF; c.put(32770, b); } },
        { "Linux with no map", SF_ON_LINUX, [](Card &c) { uint8_t b[SF_SEC] = {}; b[56] = 0x53, b[57] = 0xEF; c.put(2, b); } },
        { "an old camera's FAT16", SF_ON_FAT, [](Card &c) { exfat(c); boot_of(c, 32768, "CAMERA  "); Sector s = c.get(32768); memcpy(&s[54], "FAT16   ", 8); c.put(32768, s.data()); } },
        { "a map of one partition never formatted", SF_ON_NOTHING, [](Card &c) { exfat(c); c.s.erase(32768); } },
        { "a GUID map with nothing in it", SF_ON_OTHER, [](Card &c) { gpt(c, true); c.s.erase(2); } },
        { "a partition past the card's end", SF_ON_OTHER, [](Card &c) { exfat(c); Sector s = c.get(0); sf_u32(s.data(), 454, c.n + 5); c.put(0, s.data()); } },
        { "ones all over the first sector", SF_ON_OTHER, [](Card &c) { uint8_t b[SF_SEC]; memset(b, 0xFF, SF_SEC); c.put(0, b); } },
    };
    for (const auto &e : k) {
        Card c = { n, {} };
        e.f(c);
        CHECK(sniff(c) == e.on, "%s: %s", e.name, sf_on_word(sniff(c)));
    }
    /* a first sector that is signed but no map (some card's starting code), and one that is */
    uint8_t m[SF_SEC] = {}, type = 1;
    m[510] = 0x55, m[511] = 0xAA;
    for (int i = 446; i < 510; i++) m[i] = (uint8_t)(i * 7 | 1);
    CHECK(!sf_mbr_part(m, &type) && !type, "starting code");
    m[462] = 0x80;
    CHECK(sf_mbr_part(m, &type) == sf_rd32(m, 470) && type == m[466], "the second of four, to start from");
    m[511] = 0;
    CHECK(!sf_mbr_part(m, &type) && !type, "not signed");
    /* a partition of the map's that starts past 2 TB or at 0 is none */
    uint8_t e[SF_SEC] = {};
    memset(e, 0x11, 16), sf_u32(e, 36, 1), sf_u32(e, 32, 5);
    memset(e + 128, 0x22, 16);
    CHECK(!sf_gpt_part(e), "none of those");
    memset(e + 384, 0x33, 16), sf_u32(e, 384 + 32, 99);
    CHECK(sf_gpt_part(e) == 99, "the fourth: %u", sf_gpt_part(e));
}

/* ----------------------------------------------------------------- words */
/* Lines of at most w characters, broken at blanks, as the menu's buttons break them; 0: a word is too long. */
static int lines(const std::string &t, size_t w)
{
    int n = 0;
    size_t len = 0;
    for (size_t i = 0; i < t.size();) {
        size_t e = t.find(' ', i);
        if (e == std::string::npos) e = t.size();
        if (e - i > w) return 0;
        if (!n || len + 1 + (e - i) > w) n++, len = e - i;
        else len += 1 + (e - i);
        i = e + 1;
    }
    return n;
}

static void words(void)
{
    static const struct { uint64_t bytes; const char *t; } k[] = {
        { 0, "0 MB" }, { 67108864, "67 MB" }, { 128000000, "128 MB" }, { 949999999, "950 MB" }, { 950000000, "1 GB" },
        { 1977614336, "2 GB" }, { 3965190144ull, "4 GB" }, { 7948206080ull, "8 GB" }, { 15931539456ull, "16 GB" },
        { 31914983424ull, "32 GB" }, { 63864569856ull, "64 GB" }, { 127865454592ull, "128 GB" }, { 255869321216ull, "256 GB" },
        { 400ull * 1000000000, "400 GB" }, { 512110190592ull, "512 GB" }, { 999400000000ull, "999 GB" }, { 1000204886016ull, "1 TB" },
        { 1024209543168ull, "1 TB" }, { 1500000000000ull, "1.5 TB" }, { 2000398934016ull, "2 TB" }, { 2199023255040ull, "2.2 TB" },
    };
    for (const auto &e : k) {
        char t[16];
        sf_size_text(t, sizeof t, e.bytes);
        CHECK(!strcmp(t, e.t), "%llu bytes: %s, not %s", (unsigned long long)e.bytes, t, e.t);
        CHECK(lines(std::string("ERASES ALL ") + t, 11) <= 2 && lines(std::string(t) + " USED", 11) <= 2, "%s on its button", t);
    }
    for (int i = 0; i <= SF_ON_OTHER; i++) CHECK(*sf_on_word(i) && lines(sf_on_word(i), 11) >= 1 && lines(sf_on_word(i), 11) <= 2, "%s", sf_on_word(i));
    CHECK(!*sf_on_word(-1) && !*sf_on_word(SF_ON_OTHER + 1), "no such kind");
    std::set<std::string> seen;
    for (int i = 0; i < SF_E_N; i++) {
        const std::string w = sf_why(i), s = sf_why_line(i);
        CHECK(!w.empty() && !s.empty() && seen.insert(w).second && seen.insert(s).second, "%d: %s", i, w.c_str());
        const int n = lines("FAILED: " + w, 11);
        CHECK(n >= 1 && n <= 3, "%s: %d lines on its button", w.c_str(), n);
        CHECK(w.find_first_of("\"\\") == std::string::npos, "%s: goes into JSON as it is", w.c_str());
        CHECK(("FORMAT FAILED: " + w).size() <= 36, "%s: one line of a toast", w.c_str());
    }
    CHECK(!*sf_why(-1) && !*sf_why(SF_E_N) && !*sf_why_line(-1) && !*sf_why_line(SF_E_N), "no such reason");

    CHECK(sf_pct(0, 0) == 0 && sf_pct(0, 100) == 0 && sf_pct(99, 100) == 99 && sf_pct(100, 100) == 100 && sf_pct(5, 4) == 100, "percent");
    CHECK(sf_pct(0xFFFFFFF0u, 0xFFFFFFFFu) == 99, "of the most there can be");
    CHECK(sf_left_s(0, 100, 5000) == 0 && sf_left_s(50, 100, 999) == 0 && sf_left_s(100, 100, 5000) == 0, "too early, and over");
    CHECK(sf_left_s(10, 100, 1000) == 9 && sf_left_s(30, 100, 10000) == 24 && sf_left_s(99, 100, 10000) == 1, "what is left");
    CHECK(sf_left_s(1, 0xFFFFFFFFu, 0xFFFFFFFFu) > 1000000, "no overflow");
    static const struct { uint32_t s; const char *t; } q[] = { { 0, "-" }, { 1, "1 S" }, { 99, "99 S" }, { 100, "2 MIN" }, { 120, "2 MIN" }, { 121, "3 MIN" } };
    for (const auto &e : q) {
        char t[16];
        sf_left_text(t, sizeof t, e.s);
        CHECK(!strcmp(t, e.t), "%u s: %s", e.s, t);
    }
    for (size_t n = 1; n < 10; n++) {                  /* never past its buffer */
        char t[16];
        memset(t, 0x5A, sizeof t);
        sf_size_text(t, n, 1500000000000ull);
        CHECK(strlen(t) < n && t[n] == 0x5A, "%zu bytes", n);
    }
}

int main(void)
{
    sizes();
    layouts();
    kinds();
    words();
    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
