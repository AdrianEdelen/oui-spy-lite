// cap_del_test.cpp - `capdel *`'s card part (lib/recon_shell/src/cap_del.c) on a folder standing
// in for the card (build-host/capdel): which names are captures (what capfiles lists), every
// capture removed a few a pass and nothing else (the card log's files, other folders, a name that
// only looks like one), the file being written kept and named, a file gone already, one the card
// refuses, the card pulled half way, more kept than are named, a list that cannot grow, a pass
// with no time left still taking one; and the lines: JSON (the CAPDEL ones) at every buffer size,
// never past their buffer, the longest within CAPDEL_LINE.
//
//   test/host/run_tests.sh
#include "cap_del.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <set>
#include <string>
#include <vector>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* ------------------------------------------------------------- JSON shape */
/* A small strict reader: one value, nothing after it. */
static bool value(const char *&p);
static void ws(const char *&p)
{
    while (*p == ' ') p++;
}
static bool str(const char *&p)
{
    if (*p != '"') return false;
    for (p++; *p && *p != '"'; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20) return false;
        if (c == '\\') {
            p++;
            if (*p == 'u') {
                for (int k = 1; k <= 4; k++)
                    if (!isxdigit((unsigned char)p[k])) return false;
                p += 4;
            } else if (!strchr("\"\\/bfnrt", *p) || !*p) {
                return false;
            }
        }
    }
    if (*p != '"') return false;
    p++;
    return true;
}
static bool num(const char *&p)
{
    const char *s = p;
    if (*p == '-') p++;
    while (isdigit((unsigned char)*p)) p++;
    return p > s && isdigit((unsigned char)p[-1]);
}
static bool value(const char *&p)
{
    ws(p);
    if (*p == '"') return str(p);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']';
        bool obj = *p == '{';
        p++;
        ws(p);
        if (*p == close) { p++; return true; }
        for (;;) {
            if (obj) {
                if (!str(p)) return false;
                ws(p);
                if (*p++ != ':') return false;
            }
            if (!value(p)) return false;
            ws(p);
            if (*p == ',') { p++; ws(p); continue; }
            if (*p != close) return false;
            p++;
            return true;
        }
    }
    if (!strncmp(p, "true", 4)) { p += 4; return true; }
    if (!strncmp(p, "false", 5)) { p += 5; return true; }
    return num(p);
}
/* "CAPDEL " and one JSON object, nothing after it. */
static bool capdel_json(const std::string &l)
{
    if (l.compare(0, 8, "CAPDEL {")) return false;
    const char *p = l.c_str() + 7;
    return value(p) && !*p;
}

/* ------------------------------------------------------------ the "card" */
static std::string g_dir;
static std::set<std::string> g_busy, g_refuse;
static uint32_t g_ms;
static int g_readyFor = -1;            /* removals before the card "goes" (-1 never) */
static int g_removals;

static const char *busy(const char *name) { return g_busy.count(name) ? "being written" : nullptr; }
static int rm(const char *name)
{
    g_ms += 3;                         /* a removal: 3 ms of the card */
    g_removals++;
    if (g_refuse.count(name)) return -1;
    std::string p = g_dir + "/" + name;
    if (unlink(p.c_str()) == 0) return 0;
    return errno == ENOENT ? 1 : -1;
}
static bool ready(void) { return g_readyFor < 0 || g_removals < g_readyFor; }
static uint32_t ms(void) { return g_ms; }
static const CapDelCard k_card = { busy, rm, ready, ms };

static void touch(const std::string &name)
{
    FILE *f = fopen((g_dir + "/" + name).c_str(), "wb");
    if (f) { fputs("x", f); fclose(f); }
}
static std::set<std::string> left_on_card(void)
{
    std::set<std::string> s;
    if (DIR *d = opendir(g_dir.c_str())) {
        while (dirent *de = readdir(d))
            if (strcmp(de->d_name, ".") && strcmp(de->d_name, "..")) s.insert(de->d_name);
        closedir(d);
    }
    return s;
}
static void *grow(void *p, size_t n) { return realloc(p, n); }
static int g_growLeft = -1;
static void *grow_some(void *p, size_t n)
{
    if (g_growLeft == 0) return nullptr;
    if (g_growLeft > 0) g_growLeft--;
    return realloc(p, n);
}

/* The names off the folder, as mode_ctl.cpp's del_all takes them. */
static void collect(CapDel &d, void *(*g)(void *, size_t) = grow)
{
    if (DIR *dir = opendir(g_dir.c_str())) {
        while (dirent *de = readdir(dir)) {
            if (!capdel_is_capture(de->d_name)) continue;
            if (!capdel_add(&d, de->d_name, g)) break;
        }
        closedir(dir);
    }
}

static std::string line(int (*f)(const CapDel *, char *, size_t), const CapDel &d)
{
    char b[CAPDEL_LINE];
    int n = f(&d, b, sizeof b);
    CHECK(n >= 0 && n < (int)sizeof b, "a line of %d", n);
    return b;
}

static void fresh(void)
{
    g_busy.clear();
    g_refuse.clear();
    g_readyFor = -1;
    g_removals = 0;
    for (const std::string &n : left_on_card()) {
        std::string p = g_dir + "/" + n;
        struct stat st;
        if (!stat(p.c_str(), &st) && S_ISDIR(st.st_mode)) rmdir(p.c_str());
        else unlink(p.c_str());
    }
}

int main()
{
    /* which names are captures: what capfiles lists, what capdel * takes */
    for (const char *y : {"cap-0001.pcapng", "pcap-0002.pcap", "pcap-0002-154.pcap", "sniff-0003.pcap", "CAP-0004.PCAPNG",
                          "x.pcap", "ab.pcapng", "x.PcAp", "my capture.pcap", "123456789012345678901234567890.pcap"})
        CHECK(capdel_is_capture(y), "%s", y);
    for (const char *n : {".pcap", "pcap", "pcapng", "a.pcapn", "notes.txt", "detections.csv", "cap-0001.pcapng.tmp",
                          "12345678901234567890123456789012.pcap", "", "wigle.csv", "x.pcapng.part"})
        CHECK(!capdel_is_capture(n), "%s", n);
    CHECK(!capdel_is_capture(nullptr), "null");
    CHECK(capdel_is_capture("12345678901234567890123456789.pcapng"), "36 characters");
    CHECK(!capdel_is_capture("123456789012345678901234567890.pcapng"), "37 characters");

    g_dir = "build-host/capdel";
    mkdir("build-host", 0775);
    mkdir(g_dir.c_str(), 0775);
    fresh();

    /* a card with 150 captures and more: everything capfiles lists goes, a few a pass; the file the
     * running capture writes stays, named; the rest of the card stays */
    for (int i = 1; i <= 150; i++) {
        char n[40];
        snprintf(n, sizeof n, "cap-%04d.pcapng", i);
        touch(n);
    }
    for (const char *n : {"pcap-0001.pcap", "pcap-0001-154.pcap", "sniff-0002.pcap", "SNIFF-0003.PCAP", "cap-0151.pcapng"}) touch(n);
    for (const char *n : {"notes.txt", "cap-0009.pcapng.tmp", "readme", ".pcap"}) touch(n);
    mkdir((g_dir + "/sub.pcap").c_str(), 0775);   /* (a folder: its remove fails, so it counts as failed) */
    g_busy.insert("cap-0151.pcapng");
    {
        CapDel d = {};
        collect(d);
        CHECK(d.n == 156, "names %d", d.n);       /* 150 + 5 + the folder named like one */
        CHECK(d.cap >= d.n, "room %d", d.cap);
        int passes = 0;
        g_ms = 1000;
        bool fin = false;
        std::string prog;
        while (!fin && passes < 1000) {
            uint32_t t0 = g_ms;
            fin = capdel_step(&d, &k_card, 25);
            CHECK(g_ms - t0 <= 25 + 3, "a pass took %u ms", g_ms - t0);
            if (!fin) {
                prog = line(capdel_progress_line, d);
                CHECK(capdel_json(prog), "%s", prog.c_str());
            }
            passes++;
        }
        CHECK(fin, "done");
        CHECK(passes >= 156 * 3 / 28, "%d passes", passes);
        CHECK(d.gone == 154, "gone %d", d.gone);
        CHECK(d.failed == 1, "failed %d (the folder)", d.failed);
        CHECK(d.nkept == 1 && !strcmp(d.kept[0], "cap-0151.pcapng") && !strcmp(d.why[0], "being written"), "kept %d", d.nkept);
        std::set<std::string> want = {"notes.txt", "cap-0009.pcapng.tmp", "readme", ".pcap", "sub.pcap", "cap-0151.pcapng"};
        CHECK(left_on_card() == want, "left %zu", left_on_card().size());
        std::string done = line(capdel_done_line, d);
        CHECK(capdel_json(done), "%s", done.c_str());
        CHECK(done == "CAPDEL {\"deleted\":154,\"left\":0,\"failed\":1,\"kept\":[{\"name\":\"cap-0151.pcapng\",\"why\":\"being written\"}],"
                      "\"done\":true}", "%s", done.c_str());
        std::string ok = line(capdel_ok_line, d);
        CHECK(ok == "OK capdel * 154 deleted, 1 kept (cap-0151.pcapng being written), 1 failed", "%s", ok.c_str());
        free(d.names);
    }
    fresh();

    /* the memory copies mode_ctl.cpp dropped count too, and a card with nothing on it is done at once */
    {
        CapDel d = {};
        d.gone = 2;                                 /* ring:cap and ring:pcap */
        capdel_keep(&d, "ring:cap", "recording");
        collect(d);
        CHECK(d.n == 0, "names %d", d.n);
        CHECK(capdel_step(&d, &k_card, 25), "done at once");
        CHECK(line(capdel_done_line, d) == "CAPDEL {\"deleted\":2,\"left\":0,\"failed\":0,\"kept\":[{\"name\":\"ring:cap\",\"why\":\"recording\"}],\"done\":true}",
              "%s", line(capdel_done_line, d).c_str());
        CHECK(line(capdel_ok_line, d) == "OK capdel * 2 deleted, 1 kept (ring:cap recording)", "%s", line(capdel_ok_line, d).c_str());
        CapDel z = {};
        CHECK(capdel_step(&z, &k_card, 25), "nothing");
        CHECK(line(capdel_done_line, z) == "CAPDEL {\"deleted\":0,\"left\":0,\"failed\":0,\"kept\":[],\"done\":true}", "%s", line(capdel_done_line, z).c_str());
        CHECK(line(capdel_ok_line, z) == "OK capdel * 0 deleted", "%s", line(capdel_ok_line, z).c_str());
        free(d.names);
    }
    fresh();

    /* a file gone already (another capdel took it): neither deleted nor failed; one the card
     * refuses: failed, and still there */
    for (const char *n : {"cap-0001.pcapng", "cap-0002.pcapng", "cap-0003.pcapng"}) touch(n);
    {
        CapDel d = {};
        collect(d);
        CHECK(d.n == 3, "names %d", d.n);
        unlink((g_dir + "/cap-0002.pcapng").c_str());
        g_refuse.insert("cap-0003.pcapng");
        while (!capdel_step(&d, &k_card, 25)) {}
        CHECK(d.gone == 1 && d.failed == 1 && d.nkept == 0, "gone %d failed %d", d.gone, d.failed);
        CHECK(left_on_card() == std::set<std::string>{"cap-0003.pcapng"}, "left");
        CHECK(line(capdel_ok_line, d) == "OK capdel * 1 deleted, 1 failed", "%s", line(capdel_ok_line, d).c_str());
        free(d.names);
    }
    fresh();

    /* the card pulled half way: what is left stays on it, counted as failed */
    for (int i = 1; i <= 20; i++) {
        char n[40];
        snprintf(n, sizeof n, "pcap-%04d.pcap", i);
        touch(n);
    }
    {
        CapDel d = {};
        collect(d);
        g_readyFor = 8;
        while (!capdel_step(&d, &k_card, 25)) {}
        CHECK(d.gone == 8 && d.failed == 12, "gone %d failed %d", d.gone, d.failed);
        CHECK(left_on_card().size() == 12, "left %zu", left_on_card().size());
        free(d.names);
    }
    fresh();

    /* no time left in a pass: one file still goes, so it always ends */
    for (int i = 1; i <= 5; i++) {
        char n[40];
        snprintf(n, sizeof n, "sniff-%04d.pcap", i);
        touch(n);
    }
    {
        CapDel d = {};
        collect(d);
        int passes = 0;
        while (!capdel_step(&d, &k_card, 0)) passes++;
        CHECK(passes == 4 && d.gone == 5, "passes %d gone %d", passes, d.gone);
        free(d.names);
    }
    fresh();

    /* a list that cannot grow past its first 64 names: those go, the rest wait for the next capdel * */
    for (int i = 1; i <= 100; i++) {
        char n[40];
        snprintf(n, sizeof n, "cap-%04d.pcapng", i);
        touch(n);
    }
    {
        CapDel d = {};
        g_growLeft = 1;
        collect(d, grow_some);
        g_growLeft = -1;
        CHECK(d.n == 64 && d.cap == 64, "names %d room %d", d.n, d.cap);
        while (!capdel_step(&d, &k_card, 25)) {}
        CHECK(d.gone == 64 && left_on_card().size() == 36, "gone %d left %zu", d.gone, left_on_card().size());
        CHECK(!capdel_add(&d, "notes.txt", grow), "not a capture");
        free(d.names);
    }
    fresh();

    /* more kept than are named: all counted, the first CAPDEL_KEEP named; names a card never holds
     * (quotes, backslashes, control bytes) still make JSON */
    {
        CapDel d = {};
        for (int k = 0; k < CAPDEL_KEEP + 2; k++) {
            char n[40];
            snprintf(n, sizeof n, "cap-%04d.pcapng", k);
            capdel_keep(&d, n, "being written");
        }
        CHECK(d.nkept == CAPDEL_KEEP + 2, "kept %d", d.nkept);
        std::string done = line(capdel_done_line, d);
        CHECK(capdel_json(done), "%s", done.c_str());
        CHECK(line(capdel_ok_line, d).find("6 kept (cap-0000.pcapng being written") != std::string::npos, "%s", line(capdel_ok_line, d).c_str());
        CapDel q = {};
        capdel_keep(&q, "a\"b\\c\x01\x1f.pcap", "why \"so\"");
        done = line(capdel_done_line, q);
        CHECK(capdel_json(done), "%s", done.c_str());
        CHECK(done.find("a\\\"b\\\\c\\u0001\\u001f.pcap") != std::string::npos, "%s", done.c_str());
    }

    /* the longest lines: four kept with 36-character names, the largest counts: within CAPDEL_LINE;
     * and every buffer size from none at all: never past the end, always ended, the whole line when
     * it fits, JSON whenever it is whole */
    {
        CapDel d = {};
        d.gone = d.failed = INT_MAX;
        d.n = INT_MAX;
        d.i = 0;
        for (int k = 0; k < CAPDEL_KEEP; k++) capdel_keep(&d, "123456789012345678901234567890.pcapng", "a why of twenty-four ch.");
        d.nkept = INT_MAX;
        char big[CAPDEL_LINE * 2];
        for (auto f : {capdel_progress_line, capdel_done_line, capdel_ok_line}) {
            int need = f(&d, big, sizeof big);
            CHECK(need > 0 && need < CAPDEL_LINE, "the longest line: %d", need);
            std::string whole(big);
            CHECK((int)whole.size() == need, "%zu", whole.size());
            for (size_t cap = 0; cap <= (size_t)need + 8; cap++) {
                std::vector<char> b(cap + 16, (char)0xA5);
                int n = f(&d, b.data(), cap);
                CHECK(n == need, "cap %zu: %d", cap, n);
                for (size_t i = cap; i < cap + 16; i++) CHECK(b[i] == (char)0xA5, "cap %zu: byte %zu", cap, i);
                if (cap) {
                    CHECK(memchr(b.data(), 0, cap) != nullptr, "cap %zu: ended", cap);
                    std::string got(b.data());
                    CHECK(whole.compare(0, got.size(), got) == 0, "cap %zu: a start of the line", cap);
                    if (cap > (size_t)need) CHECK(got == whole, "cap %zu: whole", cap);
                }
            }
            if (whole.compare(0, 7, "CAPDEL ") == 0) CHECK(capdel_json(whole), "%s", whole.c_str());
        }
    }

    fresh();
    rmdir(g_dir.c_str());
    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
