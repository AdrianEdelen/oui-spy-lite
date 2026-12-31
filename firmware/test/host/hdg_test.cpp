// hdg_test: the HDG line (lib/recon_shell/src/hdg_core.c), which way the Recon points for the phone
// app's map. Angles rounded to a tenth and kept within one turn (359.96 reads 0.0, never 360.0, and a
// hair under 0 never -0.0; a running count of several turns either way); deg null until north is
// known, and when the heading is not a number; north and its age as fsw_north gives them (walk, set,
// none; whole seconds; -1 with none); still; the line cut short at every buffer size, never a byte
// past its end. Then every line, the made-up ones and a sweep of headings, offsets, ages and states,
// read as JSON: exactly its five keys in order, each value of its kind and in its range, within half a
// tenth of the heading it stands for, and no position. With a file name, the made-up lines and every
// 16th of the sweep go there too (run_tests.sh reads them back with Python's json).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "hdg_core.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);      \
        }                                                           \
    } while (0)

static FILE *s_out;   // the lines, for run_tests.sh's JSON check

// ------------------------------------------------------------ a strict JSON reader
// A flat JSON object read strictly: no blanks, strings without escapes or control bytes, numbers as
// RFC 8259 writes them, true, false and null, and nothing after the closing brace. Its fields in
// order, each with its value's text and kind: 'n' a number, 's' a string, 'b' true or false, 'z' null.
// Stricter than JSON (no blanks, no escapes), never looser.
struct Field {
    std::string key, text;
    char kind;
};

static bool digit(char c) { return c >= '0' && c <= '9'; }

static bool json_number(const char *&p)
{
    const char *s = p;
    if (*p == '-') p++;
    if (*p == '0') p++;
    else if (*p >= '1' && *p <= '9') while (digit(*p)) p++;
    else return p = s, false;
    if (*p == '.') {
        if (!digit(*++p)) return p = s, false;
        while (digit(*p)) p++;
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!digit(*p)) return p = s, false;
        while (digit(*p)) p++;
    }
    return true;
}

static bool json_string(const char *&p, std::string &out)
{
    if (*p != '"') return false;
    const char *s = ++p;
    while (*p && *p != '"') {
        if ((unsigned char)*p < 0x20 || *p == '\\') return false;
        p++;
    }
    if (*p != '"') return false;
    out.assign(s, (size_t)(p - s));
    p++;
    return true;
}

static bool flat_json(const char *p, std::vector<Field> &f)
{
    f.clear();
    if (*p++ != '{') return false;
    if (*p == '}') return !p[1];
    for (;;) {
        Field x;
        if (!json_string(p, x.key) || *p++ != ':') return false;
        const char *v = p;
        if (*p == '"') {
            if (!json_string(p, x.text)) return false;
            x.kind = 's';
        } else if (!strncmp(p, "true", 4) || !strncmp(p, "null", 4)) {
            x.kind = *p == 'n' ? 'z' : 'b';
            x.text.assign(p, 4);
            p += 4;
        } else if (!strncmp(p, "false", 5)) {
            x.kind = 'b';
            x.text = "false";
            p += 5;
        } else if (json_number(p)) {
            x.kind = 'n';
            x.text.assign(v, (size_t)(p - v));
        } else {
            return false;
        }
        f.push_back(x);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p == '}') return !p[1];
        return false;
    }
}

// ------------------------------------------------------------ the line as the app reads it
// An angle as the line writes it: a number of one decimal within 0..359.9 ("0.0", "12.3", "359.9";
// never "360.0", "-0.0", "012.3" or "12").
static bool tenth_ok(const Field &f)
{
    const std::string &t = f.text;
    if (f.kind != 'n' || t.size() < 3 || t.size() > 5) return false;
    size_t dot = t.size() - 2;
    if (t[dot] != '.' || !digit(t[dot + 1])) return false;
    for (size_t i = 0; i < dot; i++)
        if (!digit(t[i])) return false;
    if (dot > 1 && t[0] == '0') return false;
    return atof(t.c_str()) <= 359.9 + 1e-9;
}

// A whole number as JSON writes one.
static bool int_ok(const Field &f)
{
    if (f.kind != 'n' || f.text.empty()) return false;
    for (size_t i = f.text[0] == '-' ? 1 : 0; i < f.text.size(); i++)
        if (!digit(f.text[i])) return false;
    return true;
}

static int s_read;    // lines read as the app reads them

// "" when l is an HDG line as the app reads it, else what is wrong with it.
static std::string line_wrong(const std::string &l, std::vector<Field> &f)
{
    s_read++;
    if (l.compare(0, 4, "HDG ") != 0) return "no HDG head";
    if (!flat_json(l.c_str() + 4, f)) return "not JSON";
    static const char *const keys[] = { "deg", "rel", "north", "age", "still" };
    if (f.size() != 5) return "not its five keys";
    for (int i = 0; i < 5; i++)
        if (f[i].key != keys[i]) return "key " + f[i].key + " out of order";
    const Field &deg = f[0], &rel = f[1], &north = f[2], &age = f[3], &still = f[4];
    if (deg.kind != 'z' && !tenth_ok(deg)) return "deg " + deg.text;
    if (!tenth_ok(rel)) return "rel " + rel.text;
    if (north.kind != 's' || (north.text != "walk" && north.text != "set" && north.text != "none")) return "north";
    if (!int_ok(age)) return "age " + age.text;
    long a = strtol(age.text.c_str(), nullptr, 10);
    if (a < -1) return "age under -1";
    if ((north.text == "none") != (a == -1)) return "age -1 without north only";
    if (north.text == "none" && deg.kind != 'z') return "deg without north";
    if (still.kind != 'b') return "still";
    if (l.find("lat") != std::string::npos || l.find("lon") != std::string::npos) return "a position";
    return "";
}

static bool line_ok(const std::string &l)
{
    std::vector<Field> f;
    std::string why = line_wrong(l, f);
    if (why.empty()) return true;
    printf("  %s: %s\n", why.c_str(), l.c_str());
    return false;
}

// How far a printed angle is from the one it stands for, within one turn: -180..180.
static double off_by(double printed, double truth)
{
    double d = fmod(printed - truth, 360.0);
    if (d > 180) d -= 360;
    if (d < -180) d += 360;
    return d;
}

// The line for these, as hdg.cpp has it made ("" when it did not fit); kept for the JSON check
// unless keep is false.
static std::string fmt(float rel, int north, float off, uint32_t age_ms, bool still, bool keep = true)
{
    char b[HDG_LINE_MAX];
    size_t n = hdg_format(b, sizeof b, rel, north, off, age_ms, still);
    if (!n) return std::string();
    if (s_out && keep) fprintf(s_out, "%s\n", b);
    return std::string(b, n);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !(s_out = fopen(argv[1], "w"))) {
        printf("FAIL cannot write %s\n", argv[1]);
        return 1;
    }

    // ---- an angle in tenths: rounded, then within one turn
    struct { double in; int want; } k_tenths[] = {
        { 0, 0 }, { 0.04, 0 }, { 0.06, 1 }, { 12.34, 123 }, { 12.36, 124 }, { 359.94, 3599 },
        { 359.96, 0 },                                     // never 3600 (360.0)
        { 360, 0 }, { -0.04, 0 }, { -0.0, 0 },             // never -0.0
        { -0.06, 3599 }, { -90, 2700 }, { -360, 0 },
        { 725.2, 52 }, { -725.2, 3548 }, { 7200.3, 3 },    // a running count, turns either way
        { 1e7, 2800 }, { -1e7, 800 },
        { NAN, 0 }, { INFINITY, 0 }, { -INFINITY, 0 },
    };
    for (auto &t : k_tenths) CHECK(hdg_tenths(t.in) == t.want);
    // every tenth over ten turns either way, a little either side of it: that tenth, within one turn
    int bad = 0;
    for (int k = -36000; k <= 36000; k++) {
        int want = ((k % 3600) + 3600) % 3600;
        if (hdg_tenths(k * 0.1 + 0.04) != want || hdg_tenths(k * 0.1 - 0.04) != want) bad++;
    }
    CHECK(bad == 0);

    // ---- north as fsw_north names it
    CHECK(hdg_north_kind("walk") == HDG_NORTH_WALK);
    CHECK(hdg_north_kind("set") == HDG_NORTH_SET);
    CHECK(hdg_north_kind(nullptr) == HDG_NORTH_NONE);
    CHECK(hdg_north_kind("") == HDG_NORTH_NONE);
    CHECK(hdg_north_kind("none") == HDG_NORTH_NONE);
    CHECK(hdg_north_kind("Walk") == HDG_NORTH_NONE);
    CHECK(hdg_north_kind("walking") == HDG_NORTH_NONE);

    // ---- the lines
    struct { std::string got; const char *want; } k_lines[] = {
        // no north: deg null, age -1, whatever offset and age came with it
        { fmt(12.34f, HDG_NORTH_NONE, 0, 0, false), "HDG {\"deg\":null,\"rel\":12.3,\"north\":\"none\",\"age\":-1,\"still\":false}" },
        { fmt(12.36f, HDG_NORTH_NONE, 90, 42000, true), "HDG {\"deg\":null,\"rel\":12.4,\"north\":\"none\",\"age\":-1,\"still\":true}" },
        // north from a walk: the true heading is rel and the offset, the age in whole seconds
        { fmt(10, HDG_NORTH_WALK, 90, 42999, true), "HDG {\"deg\":100.0,\"rel\":10.0,\"north\":\"walk\",\"age\":42,\"still\":true}" },
        // set by hand, turned left of where the count started
        { fmt(-30, HDG_NORTH_SET, 45, 0, false), "HDG {\"deg\":15.0,\"rel\":330.0,\"north\":\"set\",\"age\":0,\"still\":false}" },
        // within one turn after rounding: 359.96 is 0.0, a hair under 0 is 0.0, never -0.0
        { fmt(359.96f, HDG_NORTH_WALK, 0, 999, false), "HDG {\"deg\":0.0,\"rel\":0.0,\"north\":\"walk\",\"age\":0,\"still\":false}" },
        { fmt(-0.04f, HDG_NORTH_SET, 0, 1000, true), "HDG {\"deg\":0.0,\"rel\":0.0,\"north\":\"set\",\"age\":1,\"still\":true}" },
        { fmt(-0.0f, HDG_NORTH_NONE, 0, 0, false), "HDG {\"deg\":null,\"rel\":0.0,\"north\":\"none\",\"age\":-1,\"still\":false}" },
        { fmt(0, HDG_NORTH_WALK, 359.96f, 0, false), "HDG {\"deg\":0.0,\"rel\":0.0,\"north\":\"walk\",\"age\":0,\"still\":false}" },
        // the offset carries it past north
        { fmt(350, HDG_NORTH_WALK, 20, 61000, false), "HDG {\"deg\":10.0,\"rel\":350.0,\"north\":\"walk\",\"age\":61,\"still\":false}" },
        // a running count: two turns right and a bit, two turns left and a bit
        { fmt(725.2f, HDG_NORTH_SET, 0, 900000, false), "HDG {\"deg\":5.2,\"rel\":5.2,\"north\":\"set\",\"age\":900,\"still\":false}" },
        { fmt(-725.2f, HDG_NORTH_WALK, 10, 5000, true), "HDG {\"deg\":4.8,\"rel\":354.8,\"north\":\"walk\",\"age\":5,\"still\":true}" },
        // the longest line
        { fmt(359.9f, HDG_NORTH_WALK, 0, UINT32_MAX, false), "HDG {\"deg\":359.9,\"rel\":359.9,\"north\":\"walk\",\"age\":4294967,\"still\":false}" },
        // a heading or an offset that is not a number: no true heading from it
        { fmt(NAN, HDG_NORTH_WALK, 10, 3000, false), "HDG {\"deg\":null,\"rel\":0.0,\"north\":\"walk\",\"age\":3,\"still\":false}" },
        { fmt(10, HDG_NORTH_SET, NAN, 0, false), "HDG {\"deg\":null,\"rel\":10.0,\"north\":\"set\",\"age\":0,\"still\":false}" },
        { fmt(INFINITY, HDG_NORTH_NONE, 0, 0, true), "HDG {\"deg\":null,\"rel\":0.0,\"north\":\"none\",\"age\":-1,\"still\":true}" },
        // a north that is not one of HDG_NORTH_*: none
        { fmt(10, 7, 90, 5000, false), "HDG {\"deg\":null,\"rel\":10.0,\"north\":\"none\",\"age\":-1,\"still\":false}" },
        { fmt(10, -1, 90, 5000, false), "HDG {\"deg\":null,\"rel\":10.0,\"north\":\"none\",\"age\":-1,\"still\":false}" },
    };
    for (auto &t : k_lines) {
        CHECK(t.got == t.want);
        if (t.got != t.want) printf("  got  %s\n  want %s\n", t.got.c_str(), t.want);
        CHECK(line_ok(t.got));
    }
    const char *longest = "HDG {\"deg\":359.9,\"rel\":359.9,\"north\":\"walk\",\"age\":4294967,\"still\":false}";
    CHECK(strlen(longest) == 72 && strlen(longest) + 1 <= HDG_LINE_MAX);

    // ---- every buffer size: the line whole with its NUL, or "" and 0; never a byte past cap
    size_t len = strlen(longest);
    for (size_t cap = 0; cap <= 100; cap++) {
        char b[128];
        memset(b, 0x5A, sizeof b);
        size_t n = hdg_format(b, cap, 359.9f, HDG_NORTH_WALK, 0, UINT32_MAX, false);
        size_t end = cap > len ? len + 1 : cap;   // what it may write: the line and its NUL, or cap
        bool past = false;
        for (size_t i = end; i < sizeof b; i++)
            if ((unsigned char)b[i] != 0x5A) past = true;
        CHECK(!past);
        if (cap > len) CHECK(n == len && memcmp(b, longest, len + 1) == 0);
        else CHECK(n == 0 && (cap == 0 || b[0] == 0));
        // the same into a buffer of exactly cap bytes, for the address sanitizer
        char *h = (char *)malloc(cap ? cap : 1);
        CHECK(hdg_format(h, cap, 359.9f, HDG_NORTH_WALK, 0, UINT32_MAX, false) == (cap > len ? len : 0));
        free(h);
    }
    CHECK(hdg_format(nullptr, 0, 10, HDG_NORTH_NONE, 0, 0, false) == 0);

    // ---- a sweep: headings over three turns either way, a little either side of each tenth, with
    // offsets near the ends of a turn, every north, ages and both states; each line read as the app
    // reads it, and its angles within half a tenth of what they stand for
    static const float k_off[] = { 0, 0.04f, 89.96f, 180, 270.05f, 359.94f, 359.96f, 359.999f };
    static const uint32_t k_age[] = { 0, 999, 1000, 61000, 900000, UINT32_MAX };
    int lines = 0, wrong = 0, far = 0, nulls = 0;
    std::vector<Field> f;
    for (int i = -10800; i <= 10800; i += 7) {
        for (double frac : { 0.0, 0.0449, -0.0449 }) {
            float rel = (float)(i * 0.1 + frac);
            for (float off : k_off) {
                for (int north = HDG_NORTH_NONE; north <= HDG_NORTH_SET; north++) {
                    uint32_t age = k_age[(unsigned)(lines % 6)];
                    bool still = lines & 1;
                    std::string l = fmt(rel, north, off, age, still, lines % 16 == 0);
                    lines++;
                    if (!line_wrong(l, f).empty()) {
                        if (wrong++ < 5) line_ok(l);
                        continue;
                    }
                    if (fabs(off_by(atof(f[1].text.c_str()), rel)) > 0.05 + 1e-6) far++;
                    if (north == HDG_NORTH_NONE) {
                        if (f[0].kind != 'z' || f[3].text != "-1") wrong++;
                        nulls++;
                    } else {
                        if (f[0].kind != 'n' || fabs(off_by(atof(f[0].text.c_str()), (double)rel + off)) > 0.05 + 1e-6) far++;
                        if (strtoul(f[3].text.c_str(), nullptr, 10) != age / 1000u) wrong++;
                        if (f[2].text != (north == HDG_NORTH_WALK ? "walk" : "set")) wrong++;
                    }
                    if (f[4].text != (still ? "true" : "false")) wrong++;
                }
            }
        }
    }
    CHECK(lines > 200000 && wrong == 0 && far == 0 && nulls == lines / 3);
    // and headings far out, not numbers, infinite
    for (float rel : { 1e7f, -1e7f, 1e30f, -1e30f, (float)NAN, (float)INFINITY, -(float)INFINITY }) {
        CHECK(line_ok(fmt(rel, HDG_NORTH_WALK, 12.5f, 2000, true)));
        CHECK(line_ok(fmt(rel, HDG_NORTH_NONE, 0, 0, false)));
    }

    if (s_out) fclose(s_out);
    printf("%d checks, %d failed, %d lines read as JSON\n", checks, fails, s_read);
    return fails ? 1 : 0;
}
