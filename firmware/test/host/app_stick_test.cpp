// app_stick_test.cpp - the app stick's pure part (lib/recon_shell/src/app_stick_core.h): the Recon as a USB stick with
// the phone app on it. The made-up stick for files of every kind of size is read here as a car radio reads one, by a
// reader written from Microsoft's FAT description: its map, its two tables, its folder, the file to the last byte; with
// --image it is written out for the system's own check of a disk (run_tests.sh: fsck_msdos or fsck.fat). Then where a
// file's pieces lie on a card (whole, in pieces, a broken table, a card that does not read), the reading ahead with a
// radio that reads on, jumps about and reads twice against a card that is slow or fails, what the screen says, which
// file on the card it is, and when the stick ends by itself.
//
//   test/host/run_tests.sh
#include "app_stick_core.h"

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

static uint32_t rnd(void)
{
    static uint64_t s = 0x9E3779B97F4A7C15ull;
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return (uint32_t)(s >> 16);
}

/* The app file's sector i: never two alike, zeros after its last byte. */
static void file_sector(uint32_t size, uint32_t i, uint8_t *b)
{
    for (uint32_t k = 0; k < AS_SEC; k++) {
        const uint64_t at = (uint64_t)i * AS_SEC + k;
        b[k] = at < size ? (uint8_t)((i * 2654435761u >> (k % 4 * 8)) ^ k * 7) : 0;
    }
}

/* The stick as app_stick.cpp answers for it. */
static void stick(const as_vol_t &v, uint32_t at, uint8_t *b)
{
    const uint32_t f = as_of_file(&v, at);
    if (f != AS_NONE) file_sector(v.size, f, b);
    else as_made(&v, at, b);
}

static uint32_t u16(const uint8_t *b, int at) { return b[at] | b[at + 1] << 8; }
static uint32_t u32(const uint8_t *b, int at) { return u16(b, at) | u16(b, at + 2) << 16; }

/* ----------------------------------------------------- the stick, as it is read */
static void look(uint32_t size, uint32_t when)
{
    as_vol_t v;
    CHECK(as_vol(&v, size, when), "%u", size);
    uint8_t b[512], c[512];
    /* the map */
    stick(v, 0, b);
    CHECK(b[510] == 0x55 && b[511] == 0xAA, "%u: map", size);
    const uint32_t part = u32(b, 454), n = u32(b, 458);
    CHECK(b[446] == 0 && b[450] == 0x0C && part == 2048 && part + n == v.sectors, "%u: part %u n %u", size, part, n);
    for (int i = 462; i < 510; i++) CHECK(!b[i], "%u: a second partition", size);
    CHECK(u32(b, 440) == v.serial && v.serial, "%u: no number", size);
    for (uint32_t i = 1; i < part; i += i < 40 ? 1 : 97) {
        stick(v, i, b);
        for (int k = 0; k < 512; k++) CHECK(!b[k], "%u: something before the partition", size);
    }
    /* the partition's first sector, by the rules for FAT32 */
    stick(v, part, b);
    CHECK(b[0] == 0xEB && b[2] == 0x90 && b[510] == 0x55 && b[511] == 0xAA, "%u: boot", size);
    CHECK(u16(b, 11) == 512, "%u", size);
    const uint32_t spc = b[13], res = u16(b, 14), fats = b[16], fat = u32(b, 36), root = u32(b, 44);
    CHECK(spc == 8 && res >= 32 && fats == 2 && u16(b, 17) == 0 && u16(b, 19) == 0 && u16(b, 22) == 0, "%u", size);
    CHECK(u32(b, 32) == n && u32(b, 28) == part && root == 2 && u16(b, 42) == 0 && b[21] == 0xF8, "%u", size);
    CHECK(u16(b, 48) == 1 && u16(b, 50) == 6 && b[66] == 0x29 && !memcmp(b + 82, "FAT32   ", 8), "%u", size);
    CHECK(!memcmp(b + 71, "OUI SPY    ", 11), "%u", size);
    const uint32_t f1 = part + res, data = f1 + 2 * fat, clusters = (n - res - 2 * fat) / spc;
    CHECK(clusters >= 65525 && (n - res - 2 * fat) % spc == 0, "%u: %u clusters", size, clusters);
    CHECK(fat * 128 >= clusters + 2 && data % 8 == 0, "%u: tables of %u, files at %u", size, fat, data);
    for (int i = 0; i < 3; i++) {                                           /* the spare ones are the same */
        stick(v, part + i, b);
        stick(v, part + 6 + i, c);
        CHECK(!memcmp(b, c, 512) && b[510] == 0x55 && b[511] == 0xAA, "%u: spare %d", size, i);
    }
    for (uint32_t i = 3; i < res; i == 5 ? i = 9 : i++) {
        stick(v, part + i, b);
        for (int k = 0; k < 512; k++) CHECK(!b[k], "%u: reserved %u", size, i);
    }
    stick(v, part + 1, b);
    CHECK(u32(b, 0) == 0x41615252 && u32(b, 484) == 0x61417272, "%u: info", size);
    const uint32_t saysFree = u32(b, 488), saysNext = u32(b, 492);
    /* the tables */
    std::vector<uint32_t> t;
    for (uint32_t i = 0; i < fat; i++) {
        stick(v, f1 + i, b);
        stick(v, f1 + fat + i, c);
        CHECK(!memcmp(b, c, 512), "%u: the tables differ at %u", size, i);
        for (int k = 0; k < 512; k += 4) t.push_back(u32(b, k));
    }
    uint32_t freeN = 0, firstFree = 0;
    for (uint32_t i = 2; i < clusters + 2; i++)
        if (!t[i]) {
            freeN++;
            if (!firstFree) firstFree = i;
        }
    for (uint32_t i = clusters + 2; i < t.size(); i++) CHECK(!t[i], "%u: past the last cluster", size);
    CHECK((t[0] & 0xFF) == 0xF8 && t[0] >> 8 == 0x0FFFFF && t[1] == 0x0FFFFFFF, "%u: %08x %08x", size, t[0], t[1]);
    CHECK(saysFree == freeN && saysNext == firstFree, "%u: %u free, says %u; next %u, says %u", size, freeN, saysFree, firstFree, saysNext);
    CHECK(t[root] >= 0x0FFFFFF8, "%u: the folder goes on", size);
    /* the folder */
    stick(v, data + (root - 2) * spc, b);
    CHECK(!memcmp(b, "OUI SPY    ", 11) && b[11] == 0x08 && !u16(b, 26) && !u32(b, 28), "%u: label", size);
    const uint8_t *l = b + 32, *e = b + 64;
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) sum = (uint8_t)(((sum & 1) << 7) + (sum >> 1) + e[i]);
    CHECK(l[0] == 0x41 && l[11] == 0x0F && !l[12] && l[13] == sum && !u16(l, 26), "%u: long name", size);
    std::string name;
    bool end = false;
    for (int i : { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 }) {
        const uint32_t w = u16(l, i);
        if (end) CHECK(w == 0xFFFF, "%u: after the name", size);
        else if (!w) end = true;
        else name += (char)w;
    }
    CHECK(name == "OUI-SPY.apk", "%u: %s", size, name.c_str());
    CHECK(!memcmp(e, "OUI-SPY APK", 11) && e[11] == 0x20 && u32(e, 28) == size, "%u: entry", size);
    CHECK((u16(e, 22) | u16(e, 24) << 16) == when, "%u: date", size);
    for (int i = 96; i < 512; i++) CHECK(!b[i], "%u: after the last entry", size);
    uint32_t cl = u16(e, 26) | u16(e, 20) << 16, left = size, at = 0;
    for (uint32_t i = 1; i < spc; i++) {
        stick(v, data + (root - 2) * spc + i, b);
        for (int k = 0; k < 512; k++) CHECK(!b[k], "%u: the folder's rest", size);
    }
    /* the file, by its chain */
    std::set<uint32_t> seen;
    while (left) {
        if (cl < 2 || cl >= clusters + 2 || !seen.insert(cl).second) {
            CHECK(false, "%u: the chain breaks at %u", size, at);
            break;
        }
        for (uint32_t i = 0; i < spc; i++, at++) {
            const uint32_t s = data + (cl - 2) * spc + i, k = left < 512 ? left : 512;
            const bool some = size < 300000 || at < 64 || left < 70000 || at % 37 == 0;
            if (some) {
                stick(v, s, b);
                file_sector(size, at, c);
                CHECK(!memcmp(b, c, 512), "%u: the file differs at sector %u", size, at);
                CHECK(left ? as_of_file(&v, s) == at : as_of_file(&v, s) == AS_NONE, "%u: sector %u", size, at);
            }
            left -= k;
        }
        cl = t[cl];
    }
    CHECK(cl >= 0x0FFFFFF8, "%u: the chain goes on", size);
    CHECK(seen.size() + 1 + freeN == clusters, "%u: clusters in nobody's chain", size);
    stick(v, v.sectors - 1, b);
    for (int k = 0; k < 512; k++) CHECK(!b[k], "%u: the last sector", size);
}

static void test_stick(void)
{
    const uint32_t when = sf_when(2026, 12, 13, 17, 5, 30);
    for (uint32_t size : { 1u, 511u, 512u, 513u, 4095u, 4096u, 4097u, 32768u, 300001u, 39349865u, 38773459u, 113u << 20, 270000000u, AS_MOST - 1, AS_MOST }) look(size, when);
    for (int i = 0; i < 12; i++) look(1 + rnd() % (AS_MOST - 1), when + i);
    as_vol_t a, b, c;
    CHECK(!as_vol(&a, 0, when) && !as_vol(&a, AS_MOST + 1, when), "no file, too big");
    as_vol(&a, 39349865, when);
    as_vol(&b, 39349866, when);
    as_vol(&c, 39349865, when + 1);
    CHECK(a.serial != b.serial && a.serial != c.serial, "another file is another stick");
    as_vol(&b, 39349865, when);
    CHECK(a.serial == b.serial, "the same file is the same stick");
}

/* ------------------------------------------------------ the file on the card */
struct Card {
    as_card_t c{};
    std::vector<uint32_t> t;               /* its table */
    uint32_t bad = AS_NONE;                /* a sector of it that does not read */
    int reads = 0;
};
static bool card_read(void *ctx, uint32_t lba, uint32_t n, uint8_t *to)
{
    Card *d = (Card *)ctx;
    d->reads++;
    for (uint32_t i = 0; i < n; i++) {
        CHECK(lba + i >= d->c.fat && lba + i < d->c.fat + d->c.fatsecs, "read outside the table: %u", lba + i);
        if (lba + i == d->bad) return false;
        for (uint32_t k = 0; k < 512; k += d->c.fat32 ? 4 : 2) {
            const uint32_t e = (lba + i - d->c.fat) * (d->c.fat32 ? 128 : 256) + k / (d->c.fat32 ? 4 : 2);
            const uint32_t w = e < d->t.size() ? d->t[e] : 0;
            if (d->c.fat32) sf_u32(to + i * 512, (int)k, w | 0xA0000000u);    /* the top four bits are nobody's */
            else sf_u16(to + i * 512, (int)k, w);
        }
    }
    return true;
}
static Card card(bool fat32, uint32_t entries, uint32_t spc)
{
    Card d;
    d.c.fat32 = fat32;
    d.c.spc = spc;
    d.c.fat = 1000;
    d.c.fatsecs = (entries * (fat32 ? 4 : 2) + 511) / 512;
    d.c.data = 1000 + 2 * d.c.fatsecs + 8;
    d.c.entries = entries;
    d.t.assign(entries, 0);
    return d;
}

static void test_runs(void)
{
    std::vector<as_run_t> r(512);
    std::vector<uint8_t> buf(8 * 512);
    for (int fat32 = 0; fat32 < 2; fat32++)
        for (uint32_t spc : { 1u, 8u, 64u })
            for (int turn = 0; turn < 60; turn++) {
                Card d = card(fat32, fat32 ? 70000 : 60000, spc);
                /* a file in pieces here and there */
                const uint32_t size = 1 + rnd() % (spc * 512 * 4000), need = (size + spc * 512 - 1) / (spc * 512);
                std::vector<uint32_t> ch;
                uint32_t at = 2 + rnd() % 1000;
                int pieces = 1;
                for (uint32_t i = 0; i < need; i++) {
                    ch.push_back(at);
                    at++;
                    if (i + 1 < need && rnd() % 200 == 0) {
                        at += 1 + rnd() % 50;                                /* clusters of another file's between */
                        pieces++;
                    }
                }
                for (uint32_t i = 0; i < need; i++) d.t[ch[i]] = i + 1 < need ? ch[i + 1] : fat32 ? 0x0FFFFFFF : 0xFFFF;
                const int n = as_runs(&d.c, ch[0], size, card_read, &d, buf.data(), 8, r.data(), 512);
                CHECK(n == pieces, "%d pieces, %d found", pieces, n);
                if (n < 1) continue;
                for (int k = 0; k < 200; k++) {
                    const uint32_t s = k == 0 ? 0 : k == 1 ? as_secs(size) - 1 : rnd() % as_secs(size);
                    uint32_t follow;
                    const uint32_t lba = as_where(r.data(), n, s, &follow);
                    CHECK(lba == d.c.data + (ch[s / spc] - 2) * spc + s % spc, "sector %u", s);
                    CHECK(follow >= 1 && s + follow <= as_secs(size), "sector %u: %u follow", s, follow);
                    const uint32_t e = s + rnd() % follow;                  /* ... and those are where it says */
                    CHECK(lba + (e - s) == d.c.data + (ch[e / spc] - 2) * spc + e % spc, "sector %u after %u", e, s);
                }
                CHECK(d.reads <= (int)(need * (fat32 ? 4 : 2) / 4096 + 2 + pieces), "%d reads of the table for %u clusters", d.reads, need);
                if (need < 3) continue;
                /* what can be wrong with it */
                CHECK(as_runs(&d.c, ch[0], size, card_read, &d, buf.data(), 8, r.data(), pieces) == pieces, "just enough room");
                if (pieces > 1) CHECK(as_runs(&d.c, ch[0], size, card_read, &d, buf.data(), 8, r.data(), pieces - 1) == AS_R_PIECES, "too many");
                const uint32_t cut = ch[need / 2], was = d.t[cut];
                for (uint32_t w : { 0u, 1u, d.c.entries, fat32 ? 0x0FFFFFF7u : 0xFFF7u, fat32 ? 0x0FFFFFFFu : 0xFFFFu }) {
                    d.t[cut] = w;
                    CHECK(as_runs(&d.c, ch[0], size, card_read, &d, buf.data(), 8, r.data(), 512) == AS_R_BROKEN, "cut with %x", w);
                }
                d.t[cut] = was;
                d.bad = d.c.fat + cut * (fat32 ? 4 : 2) / 512;
                CHECK(as_runs(&d.c, ch[0], size, card_read, &d, buf.data(), 8, r.data(), 512) == AS_R_READ, "the table does not read");
            }
    Card d = card(true, 70000, 8);
    CHECK(as_runs(&d.c, 0, 100, card_read, &d, buf.data(), 8, r.data(), 512) == AS_R_BROKEN, "no first cluster");
    CHECK(as_runs(&d.c, 5, 0, card_read, &d, buf.data(), 8, r.data(), 512) == AS_R_BROKEN, "an empty file");

    uint8_t h[4] = { 'P', 'K', 3, 4 }, t[22] = { 'P', 'K', 5, 6 };
    CHECK(as_whole(h, t), "a whole one");
    t[20] = 5;
    CHECK(!as_whole(h, t), "a note after it: not the end");
    t[20] = 0;
    t[0] = 0;
    CHECK(!as_whole(h, t), "cut short");
    t[0] = 'P';
    h[2] = 0;
    CHECK(!as_whole(h, t), "no zip");
}

/* ---------------------------------------------------------- reading ahead */
struct Ahead {
    uint32_t size;
    as_ahead_t a;
    std::vector<uint8_t> b0, b1;
    int work = -1;
    uint32_t workN = 0;
    explicit Ahead(uint32_t s) : size(s), b0(AS_AHEAD * 512), b1(AS_AHEAD * 512) { as_ahead(&a, s, b0.data(), b1.data()); }
    bool start()
    {
        if (work >= 0) return false;
        work = as_work(&a, &workN);
        if (work < 0) return false;
        CHECK(workN && workN <= AS_AHEAD && a.s[work].busyAt + workN <= as_secs(size), "work of %u at %u", workN, a.s[work].busyAt);
        memset(a.s[work].buf, 0xEE, AS_AHEAD * 512);                         /* whoever reads it now reads rubbish */
        return true;
    }
    void finish(bool ok)
    {
        if (ok)
            for (uint32_t i = 0; i < workN; i++) file_sector(size, a.s[work].busyAt + i, a.s[work].buf + i * 512);
        as_done(&a, work, ok);
        work = -1;
    }
};

static void test_ahead(void)
{
    uint8_t w[512];
    /* a radio that looks at the end, at the start, reads on, jumps and reads again; a card that answers when it likes
     * and now and then not at all */
    for (int turn = 0; turn < 400; turn++) {
        const uint32_t size = 1 + rnd() % (turn % 3 ? 400 * 512 : 3000 * 512), secs = as_secs(size);
        const int badOne = turn % 4 == 0 ? 8 : 0;
        Ahead x(size);
        uint32_t at = turn % 2 ? secs - 1 : 0, left = secs + 300;
        int stuck = 0;
        while (left) {
            if (++stuck > 4000) {
                CHECK(false, "turn %d: it hangs at %u of %u", turn, at, secs);
                break;
            }
            const uint32_t act = rnd() % 4;
            if (act == 0) x.start();
            else if (act == 1) {
                if (x.work >= 0) x.finish(!badOne || rnd() % badOne);
            } else {
                const uint8_t *p = nullptr;
                uint32_t n = 0;
                const int r = as_take(&x.a, at, &p, &n);
                if (r != AS_T_HAVE) continue;
                CHECK(n >= 1 && n <= AS_AHEAD && at + n <= secs, "turn %d: %u at %u", turn, n, at);
                const uint32_t k = n < 8 ? n : 1 + rnd() % 8;
                for (uint32_t i = 0; i < k; i++) {
                    file_sector(size, at + i, w);
                    CHECK(!memcmp(p + i * 512, w, 512), "turn %d: wrong at %u", turn, at + i);
                }
                as_used(&x.a, at, k);
                stuck = 0;
                left -= left < k ? left : k;
                at += k;
                if (at >= secs || rnd() % 60 == 0) at = rnd() % secs;
            }
        }
    }
    /* read from end to end, the card twice as fast as USB: once it is under way the radio never waits; and a card
     * somewhat slower than USB is what holds it up, nothing else */
    for (uint32_t cardUs : { 170u, 400u, 900u }) {                           /* a sector off the card; USB takes 640 us for one */
        const uint32_t size = 20u << 20, secs = as_secs(size);
        Ahead x(size);
        uint64_t now = 0, cardAt = 0, usbAt = 0;
        uint32_t at = 0, waits = 0;
        while (at < secs) {
            if (x.work < 0) {
                if (x.start()) cardAt = now + 1000 + (uint64_t)x.workN * cardUs;
            } else if (now >= cardAt) x.finish(true);
            if (now >= usbAt) {
                const uint8_t *p = nullptr;
                uint32_t n = 0;
                if (as_take(&x.a, at, &p, &n) == AS_T_HAVE) {
                    n = n < 8 ? n : 8;
                    as_used(&x.a, at, n);
                    at += n;
                    usbAt = (now - usbAt < 100 ? usbAt : now) + n * 640;    /* (this clock's steps are no wait) */
                } else waits++;
            }
            now += 100;
        }
        const double slow = (double)now / ((double)secs * 640), card = (double)cardUs / 640 * 1.03 + 0.001;
        CHECK(slow < (card > 1 ? card * 1.02 : 1.01), "a card of %u us: %.3f of USB's own time, %u waits", cardUs, slow, waits);
        CHECK(x.a.jumps == 1, "%u jumps", x.a.jumps);
    }
}

/* -------------------------------------------------------- what has gone out */
static void test_gone(void)
{
    static as_gone_t g;
    const uint32_t size = 39349865, secs = as_secs(size);
    as_gone(&g, size);
    CHECK(g.all == (secs + 63) / 64 && !g.n, "%u", g.all);
    CHECK(as_state(false, false, &g, 0) == AS_PLUG, "nothing on the port");
    as_went(&g, secs - 8, 8);                                               /* its list, at the end */
    as_went(&g, secs - 8, 8);
    CHECK(g.n == 1, "%u", g.n);
    CHECK(as_state(true, false, &g, 0) == AS_OPEN, "it only looks");
    for (uint32_t at = 0; at < secs; at += 8) as_went(&g, at, at + 8 < secs ? 8 : secs - at);
    CHECK(g.n == g.all && as_state(true, false, &g, 0) == AS_DONE && as_state(false, true, &g, 99999) == AS_DONE, "%u of %u", g.n, g.all);
    as_gone(&g, size);
    for (uint32_t at = 0; at < secs / 2; at += 8) as_went(&g, at, 8);
    CHECK(as_state(true, false, &g, 100) == AS_COPY && as_state(true, false, &g, AS_HALT_MS) == AS_HALT && as_state(false, false, &g, 0) == AS_PLUG, "half way");
    CHECK(as_state(true, true, &g, 100) == AS_CARDBAD && as_state(false, true, &g, 100) == AS_CARDBAD, "the card gave out half way");
    CHECK(sf_pct(g.n, g.all) == 49 || sf_pct(g.n, g.all) == 50, "%d%%", sf_pct(g.n, g.all));
    as_gone(&g, AS_MOST);
    as_went(&g, 0, as_secs(AS_MOST));
    CHECK(g.n == g.all && g.all == sizeof g.bit * 8, "the biggest: %u of %u", g.n, g.all);
    for (uint32_t s : { 1u, 512u, 32768u, 32769u }) {
        as_gone(&g, s);
        for (uint32_t i = 0; i < as_secs(s); i++) as_went(&g, i, 1);
        CHECK(g.n == g.all && g.all == (as_secs(s) + 63) / 64, "%u: %u of %u", s, g.n, g.all);
    }
    /* every state has its words, for a screen 320 wide: no line of them is longer than it can be */
    for (int st = AS_LOOK; st <= AS_DONE; st++) {
        const char *s = as_say(st);
        CHECK(*s && strlen(s) <= 36, "%d: %s", st, s);
    }
    CHECK(!*as_say(99), "none");
}

/* Which file on the card is the app, and the end of its last sector. */
static void test_file(void)
{
    for (const char *n : { "OUI-SPY.apk", "a.apk", "x.APK", "oui-spy-recon-0.2.336-arm64.Apk" }) CHECK(as_named(n), "%s", n);
    for (const char *n : { "._OUI-SPY.apk", ".apk", "apk", "OUI-SPY.apk.part", "OUI-SPY.zip", "", "x.apk " }) CHECK(!as_named(n), "%s", n);
    const uint32_t d = sf_when(2026, 12, 13, 18, 0, 0), later = sf_when(2026, 12, 14, 9, 0, 0);
    struct { const char *a; uint32_t aw; const char *b; uint32_t bw; } k[] = {
        { "OUI-SPY-0.2.336.apk", d, "firefox.apk", later },                 /* ours, though older */
        { "oui.apk", d, "waze.apk", d },
        { "OUI-SPY-0.2.336.apk", later, "OUI-SPY-0.2.335.apk", d },         /* the later one */
        { "a.apk", later, "z.apk", d },
        { "OUI-SPY-0.2.336.apk", d, "OUI-SPY-0.2.335.apk", d },             /* the same minute: the higher number */
        { "OUI-SPY-0.2.340.apk", d, "OUI-SPY-0.2.99.apk", d },
        { "oui-spy-0.10.0.apk", d, "OUI-SPY-0.9.9.apk", d },
        { "OUI-SPY-0.2.336-arm64.apk", d, "OUI-SPY-0.2.335.apk", d },
    };
    for (auto &c : k) {
        CHECK(as_better(c.a, c.aw, c.b, c.bw), "%s before %s", c.a, c.b);
        CHECK(!as_better(c.b, c.bw, c.a, c.aw), "%s not before %s", c.b, c.a);
    }
    CHECK(!as_better("OUI.apk", d, "OUI.apk", d), "itself");
    for (uint32_t size : { 1u, 511u, 512u, 513u, 32768u, 40000u }) {
        const uint32_t secs = as_secs(size);
        for (uint32_t at = 0; at < secs; at += 7) {
            const uint32_t n = secs - at < 7 ? secs - at : 7;
            std::vector<uint8_t> b(n * AS_SEC, 0xA5);
            as_clean(size, at, n, b.data());
            bool ok = true;
            for (uint32_t i = 0; i < n * AS_SEC; i++) ok = ok && b[i] == (at * AS_SEC + i < size ? 0xA5 : 0);
            CHECK(ok, "%u: sectors %u on", size, at);
        }
    }
    as_clean(700, 1, 0, nullptr);
}

/* When the stick ends without a button. */
static void test_over(void)
{
    static const struct { const char *name, *v; } k_names[] = {
        { "oui-spy-recon-0.2.335.apk", "0.2.335" }, { "oui-spy-recon-0.2.335-arm64-v8a.apk", "0.2.335" }, { "recon.apk", nullptr },
        { "recon (1).apk", nullptr }, { "recon 1.apk", nullptr }, { "1.0.apk", "1.0" }, { "v2.apk", nullptr }, { "a.1.2..apk", "1.2" },
        { "a 10.20.30 (2).apk", "10.20.30" }, { "1.2.3.4.5.6.7.8.apk", nullptr }, { "x1.2y3.4.apk", "3.4" },
    };
    for (auto &k : k_names) {
        char v[12] = "?";
        const bool has = as_version(k.name, v, sizeof v);
        CHECK(has == (k.v != nullptr) && (!has || !strcmp(v, k.v)), "%s: %s", k.name, has ? v : "none");
    }
    for (int st : { AS_NOCARD, AS_NOFAT, AS_NOAPP, AS_TORN, AS_PIECES, AS_CARDBAD, AS_NOUSB }) {
        CHECK(!as_over(st, false, false, AS_WHY_MS - 1, AS_WHY_MS - 1, AS_WHY_MS + 20000), "%d: it can be read", st);
        CHECK(as_over(st, false, false, AS_WHY_MS, AS_WHY_MS, AS_WHY_MS + 20000), "%d: over", st);
        CHECK(!as_over(st, true, false, 0, 20000, 900000), "%d: the card gave out half way: it can be read", st);
    }
    CHECK(!as_over(AS_LOOK, false, false, 120000, 120000, 120000), "a slow card");
    CHECK(!as_over(AS_PLUG, false, false, AS_WAIT_MS - 1, 0, AS_WAIT_MS - 1), "waits for the radio");
    CHECK(as_over(AS_PLUG, false, false, AS_WAIT_MS, 0, AS_WAIT_MS), "nobody came");
    CHECK(!as_over(AS_OPEN, true, false, 0, 900000, 900000), "someone looks for the file on the radio");
    CHECK(!as_over(AS_COPY, true, false, 0, 100, 60000) && !as_over(AS_HALT, true, false, 0, 600000, 700000), "copying, halted");
    CHECK(!as_over(AS_DONE, true, false, 0, AS_LAST_MS - 1, 200000), "INSTALL not tapped yet");
    CHECK(as_over(AS_DONE, true, false, 0, AS_LAST_MS, 200000), "done");
    CHECK(!as_over(AS_DONE, false, false, AS_OUT_MS - 1, 9000, 200000) && as_over(AS_DONE, false, false, AS_OUT_MS, 9000, 200000), "done, pulled out");
    CHECK(!as_over(AS_OPEN, true, true, 0, AS_OUT_MS - 1, 60000) && as_over(AS_OPEN, true, true, 0, AS_OUT_MS, 60000), "told to go");
    for (int st = AS_LOOK; st <= AS_DONE; st++) CHECK(as_over(st, true, false, 0, 0, AS_TOP_MS), "%d: half an hour", st);
}

/* The partition alone, for the system's own check of a disk: what is zero is left out of the file. */
static int image(const char *path, uint32_t size, bool whole)
{
    as_vol_t v;
    if (!as_vol(&v, size, sf_when(2026, 12, 13, 17, 5, 30))) return 1;
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    uint8_t b[512];
    static const uint8_t none[512] = { 0 };
    const uint32_t from = whole ? 0 : AS_PART;
    for (uint32_t i = from; i < v.sectors; i++) {
        stick(v, i, b);
        if (!memcmp(b, none, 512) && i + 1 < v.sectors) continue;
        fseek(f, (long)(i - from) * 512, SEEK_SET);
        if (fwrite(b, 512, 1, f) != 1) return 1;
    }
    return fclose(f) ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--image")) return image(argv[2], (uint32_t)strtoul(argv[3], nullptr, 0), false);
    if (argc == 4 && !strcmp(argv[1], "--stick")) return image(argv[2], (uint32_t)strtoul(argv[3], nullptr, 0), true);
    test_stick();
    test_runs();
    test_ahead();
    test_gone();
    test_file();
    test_over();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
