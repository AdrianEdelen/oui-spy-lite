// fox_probe_test: a probe hunt's plain C (lib/recon_shell/src/fox_probe_core.c), with the fox track's
// (fox_track_core.c) for where its readings go:
//
//   the name     `fox target probe <ssid>`'s text, 1 to 32 bytes of any kind, spaces kept; probehex's
//                hex, 2 to 64 digits of either case, an even count, nothing else
//   the match    the same bytes exactly: case, spaces, length; never a wildcard probe, never with no name
//   JSON         quotes, backslashes, control bytes and 0x7F escaped, UTF-8 kept, a byte that is not
//                UTF-8 as its Latin-1 character; read back by a strict JSON reader to the characters it
//                stands for; at every buffer size whole escapes only, never a byte past the end
//   the screen   printable ASCII as it is, any other character one '?'; the OK line's text a line keeps
//   the key      "P" and 16 hex digits, never a MAC, one key a name over every name of one and two bytes
//                and a crowd of made-up ones
//   the lines    FOXPROBE exactly, the FOX line exactly as it always was with no probe hunt and with its
//                three keys after the others in one, cut short at every size; each read as JSON, its keys
//                in order, its values of their kind
//   the track    a probe request's reading in the second's point as "probe" (FOXPT, FOXEST), averaged in
//                mW as every reading is, Wi-Fi's P0 prior for the fit
//
// Every FOXPROBE and FOX line goes to the file given (build-host/probe_lines.txt) for run_tests.sh's
// JSON check with Python's json. The network names are made up; so are the addresses (locally
// administered) and the positions (the South Pacific, no land).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "fox_probe_core.h"
#include "fox_track_core.h"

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
static int s_read;    // lines read back as JSON here

static fp_name_t name_of(const std::string &s)
{
    fp_name_t n;
    bool ok = fp_from_text(&n, s.data(), s.size());
    if (!ok) memset(&n, 0, sizeof n);
    return n;
}

// ------------------------------------------------------------ a strict JSON reader
// One flat JSON object, strictly: no blanks, strings with JSON's escapes (\uXXXX and surrogate pairs
// read to their character), no raw control byte and only UTF-8 in them, numbers as RFC 8259 writes
// them, true, false and null, nothing after the closing brace. Its fields in order: 's' a string
// (str its characters as UTF-8), 'n' a number (text), 'b' true or false, 'z' null.
struct Field {
    std::string key, text, str;
    char kind;
};

static void utf8_put(std::string &o, unsigned cp)
{
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) o += (char)(0xC0 | cp >> 6), o += (char)(0x80 | (cp & 0x3F));
    else if (cp < 0x10000) o += (char)(0xE0 | cp >> 12), o += (char)(0x80 | ((cp >> 6) & 0x3F)), o += (char)(0x80 | (cp & 0x3F));
    else
        o += (char)(0xF0 | cp >> 18), o += (char)(0x80 | ((cp >> 12) & 0x3F)), o += (char)(0x80 | ((cp >> 6) & 0x3F)),
            o += (char)(0x80 | (cp & 0x3F));
}

// The UTF-8 character at p (n bytes left): its length, 0 when it is none.
static size_t utf8_len(const unsigned char *p, size_t n)
{
    unsigned c = p[0], cp;
    size_t len;
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) len = 2, cp = c & 0x1F;
    else if ((c & 0xF0) == 0xE0) len = 3, cp = c & 0x0F;
    else if ((c & 0xF8) == 0xF0) len = 4, cp = c & 0x07;
    else return 0;
    if (len > n) return 0;
    for (size_t i = 1; i < len; i++) {
        if ((p[i] & 0xC0) != 0x80) return 0;
        cp = cp << 6 | (p[i] & 0x3F);
    }
    if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return 0;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return len;
}

static int hex4(const char *p)
{
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v << 4 | d;
    }
    return v;
}

static bool json_string(const char *&p, std::string &out)
{
    if (*p != '"') return false;
    p++;
    out.clear();
    for (;;) {
        unsigned char c = (unsigned char)*p;
        if (!c || c < 0x20) return false;                  // the end, or a raw control byte
        if (c == '"') {
            p++;
            return true;
        }
        if (c == '\\') {
            char e = p[1];
            p += 2;
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                int u = hex4(p);
                if (u < 0) return false;
                p += 4;
                unsigned cp = (unsigned)u;
                if (cp >= 0xD800 && cp <= 0xDBFF) {         // a surrogate pair
                    if (p[0] != '\\' || p[1] != 'u') return false;
                    int lo = hex4(p + 2);
                    if (lo < 0xDC00 || lo > 0xDFFF) return false;
                    p += 6;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (unsigned)(lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return false;
                }
                utf8_put(out, cp);
                break;
            }
            default: return false;
            }
            continue;
        }
        size_t l = utf8_len((const unsigned char *)p, strlen(p));
        if (!l) return false;                              // JSON text is UTF-8
        out.append(p, l);
        p += l;
    }
}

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
    return true;
}

static bool json_object(const std::string &s, std::vector<Field> &out)
{
    out.clear();
    const char *p = s.c_str();
    if (*p++ != '{') return false;
    if (*p == '}') return !p[1];
    for (;;) {
        Field f;
        if (!json_string(p, f.key) || *p++ != ':') return false;
        const char *v = p;
        if (*p == '"') {
            if (!json_string(p, f.str)) return false;
            f.kind = 's';
        } else if (!strncmp(p, "true", 4) || !strncmp(p, "false", 5)) {
            p += *p == 't' ? 4 : 5;
            f.kind = 'b';
        } else if (!strncmp(p, "null", 4)) {
            p += 4;
            f.kind = 'z';
        } else if (json_number(p)) {
            f.kind = 'n';
        } else {
            return false;
        }
        f.text.assign(v, (size_t)(p - v));
        out.push_back(f);
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '}') return false;
        return !p[1];
    }
}

// What JSON should read back for a name's bytes: UTF-8 as it is, any other byte its Latin-1 character.
static std::string reads_as(const uint8_t *b, size_t n)
{
    std::string o;
    for (size_t i = 0; i < n;) {
        size_t l = b[i] >= 0x80 ? utf8_len(b + i, n - i) : 1;
        if (l) {
            o.append((const char *)b + i, l);
            i += l;
        } else {
            utf8_put(o, b[i]);
            i++;
        }
    }
    return o;
}

static bool is_mac(const std::string &m)
{
    if (m.size() != 17) return false;
    for (int i = 0; i < 17; i++) {
        char c = m[i];
        if (i % 3 == 2 ? c != ':' : !(digit(c) || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

static bool is_int(const Field &f) { return f.kind == 'n' && f.text.find('.') == std::string::npos; }

// A FOXPROBE line read as JSON: its four keys in order, each of its kind; the name it carries.
static bool probe_line_ok(const std::string &l, std::string *ssid = nullptr)
{
    if (l.compare(0, 9, "FOXPROBE ")) return false;
    std::vector<Field> f;
    if (!json_object(l.substr(9), f) || f.size() != 4) return false;
    if (f[0].key != "ssid" || f[1].key != "mac" || f[2].key != "rssi" || f[3].key != "ch") return false;
    if (f[0].kind != 's' || f[1].kind != 's' || !is_mac(f[1].str) || !is_int(f[2]) || !is_int(f[3])) return false;
    long r = atol(f[2].text.c_str()), ch = atol(f[3].text.c_str());
    if (r < -127 || r > -1 || ch < 0 || ch > 255 || f[0].str.empty()) return false;
    if (ssid) *ssid = f[0].str;
    s_read++;
    return true;
}

// The FOX line read as JSON: its seven keys in order, and with a probe hunt its three more after them.
static bool fox_line_ok(const std::string &l, bool probe, std::string *name = nullptr)
{
    static const char *const k[] = { "target", "rssi", "ago", "tracking", "buzzer", "led", "sweep", "probe", "pmac", "pago" };
    static const char kinds[] = "snnbbbsssn";
    if (l.compare(0, 4, "FOX ")) return false;
    std::vector<Field> f;
    if (!json_object(l.substr(4), f) || f.size() != (probe ? 10u : 7u)) return false;
    for (size_t i = 0; i < f.size(); i++)
        if (f[i].key != k[i] || f[i].kind != kinds[i]) return false;
    if (!is_int(f[1]) || !is_int(f[2]) || (f[6].str != "once" && f[6].str != "continuous")) return false;
    if (probe) {
        if (!f[0].str.empty() || f[7].str.empty() || !is_int(f[9])) return false;
        long pago = atol(f[9].text.c_str());
        if (pago < -1 || (pago == -1) != f[8].str.empty() || (!f[8].str.empty() && !is_mac(f[8].str))) return false;
        if (name) *name = f[7].str;
    }
    s_read++;
    return true;
}

static void dump(const char *line)
{
    if (!s_out) return;
    size_t n = strlen(line);
    if (n && line[n - 1] == '\n') n--;
    fprintf(s_out, "%.*s\n", (int)n, line);
}

// ------------------------------------------------------------------- the name
static void testName()
{
    fp_name_t n;
    CHECK(fp_from_text(&n, "Made Up Net", 11) && n.n == 11 && !memcmp(n.b, "Made Up Net", 11));
    CHECK(fp_from_text(&n, " two  spaces ", 13) && n.n == 13 && n.b[0] == ' ' && n.b[12] == ' ');   // spaces kept
    std::string s32(32, 'q'), s33(33, 'q');
    CHECK(fp_from_text(&n, s32.data(), 32) && n.n == 32);
    CHECK(!fp_from_text(&n, s33.data(), 33) && n.n == 0);
    CHECK(!fp_from_text(&n, "", 0) && n.n == 0);
    CHECK(!fp_from_text(&n, nullptr, 3) && n.n == 0);
    const char raw[] = { 'a', 0, '\n', (char)0xFF, 'z' };              // any bytes: a NUL, a newline, 0xFF
    CHECK(fp_from_text(&n, raw, sizeof raw) && n.n == 5 && n.b[1] == 0 && n.b[3] == 0xFF);

    // hex: 2 to 64 digits, an even count, either case, nothing else
    CHECK(fp_from_hex(&n, "4D61646555704E6574", 18) && n.n == 9 && !memcmp(n.b, "MadeUpNet", 9));
    CHECK(fp_from_hex(&n, "4d61646555704e6574", 18) && n.n == 9 && !memcmp(n.b, "MadeUpNet", 9));
    CHECK(fp_from_hex(&n, "00", 2) && n.n == 1 && n.b[0] == 0);
    CHECK(fp_from_hex(&n, "fF", 2) && n.n == 1 && n.b[0] == 0xFF);
    std::string h64(64, 'a'), h66(66, 'a');
    CHECK(fp_from_hex(&n, h64.data(), 64) && n.n == 32 && n.b[31] == 0xAA);
    for (const char *bad : { "", "4", "414", "0x41", "41 42", "4G", "zz", " 41", "41 ", "41:42", "-41" }) {
        CHECK(!fp_from_hex(&n, bad, strlen(bad)) && n.n == 0);
    }
    CHECK(!fp_from_hex(&n, h66.data(), 66) && n.n == 0);
    CHECK(!fp_from_hex(&n, nullptr, 2));
    // every byte value through hex and back
    for (int b = 0; b < 256; b++) {
        char hx[3];
        snprintf(hx, sizeof hx, "%02x", b);
        CHECK(fp_from_hex(&n, hx, 2) && n.n == 1 && n.b[0] == b);
    }
}

// ------------------------------------------------------------------- the match
static void testMatch()
{
    fp_name_t t = name_of("Made Up Net"), none;
    memset(&none, 0, sizeof none);
    const uint8_t *m = (const uint8_t *)"Made Up Net";
    CHECK(fp_match(&t, m, 11));
    CHECK(!fp_match(&t, (const uint8_t *)"made up net", 11));      // case counts
    CHECK(!fp_match(&t, (const uint8_t *)"Made Up Net ", 12));     // a space more
    CHECK(!fp_match(&t, (const uint8_t *)"Made Up Ne", 10));       // a prefix
    CHECK(!fp_match(&t, (const uint8_t *)"Made  Up Net", 12));
    CHECK(!fp_match(&t, (const uint8_t *)"Made Up Neu", 11));
    CHECK(!fp_match(&t, nullptr, 0) && !fp_match(&t, m, 0));       // a wildcard probe: any network, never the name
    CHECK(!fp_match(&none, m, 11) && !fp_match(&none, nullptr, 0) && !fp_match(nullptr, m, 11));
    fp_name_t z;
    const uint8_t zb[] = { 0, 0 };
    fp_from_hex(&z, "0000", 4);
    CHECK(fp_match(&z, zb, 2) && !fp_match(&z, zb, 1));
    // the same
    fp_name_t a = name_of("Kettle Lamp"), b = name_of("Kettle Lamp"), c = name_of("Kettle Lamq");
    CHECK(fp_same(&a, &b) && !fp_same(&a, &c) && fp_same(&none, &none) && !fp_same(&a, &none));
}

// ------------------------------------------------------------------- JSON
// The made-up names the lines are checked on: plain, quotes and backslashes, control bytes, 0x7F,
// UTF-8 of two, three and four bytes, bytes that are not UTF-8 (alone, cut short, overlong, a
// surrogate, past U+10FFFF), all 32 bytes escaped.
static std::vector<std::string> tricky()
{
    std::vector<std::string> v = {
        "Made Up Net",
        "q\"uote\\back/slash",
        std::string("tab\there\nnew\rret\bbs\ffeed", 24),
        std::string("\x01\x02\x1f\x7f", 4),
        std::string("\0nul", 4),
        "Caf\xC3\xA9 Lumen",                         // U+00E9
        "\xE2\x82\xAC 5 Lantern",                    // U+20AC
        "\xF0\xA0\x80\x80 Grove",                    // U+20000
        "Caf\xE9 Latin1",                            // 0xE9 alone: Latin-1
        "cut \xE2\x82",                              // a three-byte character cut short
        "\x80\xBF lone",                             // continuation bytes alone
        "\xC0\x80 overlong",                         // NUL, overlong
        "\xED\xA0\x80 surrogate",                    // U+D800 as UTF-8
        "\xF4\x90\x80\x80 big",                      // past U+10FFFF
        "\xFF\xFE\xFD",
        std::string(32, '"'),
        std::string(32, '\x01'),
        std::string(32, '\xE9'),
        " lead and trail ",
        "-",
    };
    return v;
}

static void testJson()
{
    char out[FP_JSON_MAX];
    fp_json(out, sizeof out, (const uint8_t *)"a\"b\\c", 5);
    CHECK(!strcmp(out, "a\\\"b\\\\c"));
    fp_json(out, sizeof out, (const uint8_t *)"\n\r\t\b\f", 5);
    CHECK(!strcmp(out, "\\n\\r\\t\\b\\f"));
    fp_json(out, sizeof out, (const uint8_t *)"\x01\x1f\x7f", 3);
    CHECK(!strcmp(out, "\\u0001\\u001f\\u007f"));
    const uint8_t nul[] = { 'a', 0, 'b' };
    CHECK(fp_json(out, sizeof out, nul, 3) == 8 && !strcmp(out, "a\\u0000b"));
    fp_json(out, sizeof out, (const uint8_t *)"Caf\xC3\xA9", 5);
    CHECK(!strcmp(out, "Caf\xC3\xA9"));                     // UTF-8 kept
    fp_json(out, sizeof out, (const uint8_t *)"Caf\xE9", 4);
    CHECK(!strcmp(out, "Caf\\u00e9"));                      // a byte that is not UTF-8: its Latin-1 character
    fp_json(out, sizeof out, (const uint8_t *)"\xE2\x82", 2);
    CHECK(!strcmp(out, "\\u00e2\\u0082"));
    fp_json(out, sizeof out, (const uint8_t *)"\xC0\x80", 2);
    CHECK(!strcmp(out, "\\u00c0\\u0080"));
    fp_json(out, sizeof out, (const uint8_t *)"\xED\xA0\x80", 3);
    CHECK(!strcmp(out, "\\u00ed\\u00a0\\u0080"));
    fp_json(out, sizeof out, (const uint8_t *)"\xF0\xA0\x80\x80", 4);
    CHECK(!strcmp(out, "\xF0\xA0\x80\x80"));
    // the longest: 32 bytes each \u00XX, and its NUL
    std::string e32(32, '\xE9');
    CHECK(fp_json(out, sizeof out, (const uint8_t *)e32.data(), 32) == FP_JSON_MAX - 1 && strlen(out) == FP_JSON_MAX - 1);
    CHECK(fp_json(out, 0, (const uint8_t *)"x", 1) == 0);
    CHECK(fp_json(out, sizeof out, nullptr, 3) == 0 && out[0] == 0);

    // every made-up name, at every buffer size: inside quotes it is JSON, and reads back to the name's
    // characters when whole; cut short only between escapes, never a byte past the end
    for (const std::string &nm : tricky()) {
        const uint8_t *b = (const uint8_t *)nm.data();
        size_t n = nm.size() > 32 ? 32 : nm.size();
        char whole[FP_JSON_MAX];
        size_t wl = fp_json(whole, sizeof whole, b, n);
        std::string got;
        const char *p;
        std::string q = std::string("\"") + whole + "\"";
        p = q.c_str();
        CHECK(json_string(p, got) && !*p && got == reads_as(b, n));
        for (size_t cap = 1; cap <= FP_JSON_MAX + 4; cap++) {
            std::vector<char> buf(cap + 8, '#');
            size_t k = fp_json(buf.data(), cap, b, n);
            bool past = false;
            for (size_t i = cap; i < cap + 8; i++) past |= buf[i] != '#';
            CHECK(!past && k < cap && buf[k] == 0 && k <= wl && !strncmp(buf.data(), whole, k));
            std::string qq = std::string("\"") + buf.data() + "\"";
            const char *pp = qq.c_str();
            std::string g2;
            CHECK(json_string(pp, g2) && !*pp);            // a whole escape or none: still a string
        }
    }
}

// ------------------------------------------------------------- the screen, the OK line
static void testShown()
{
    char o[FP_SHOW_MAX];
    CHECK(fp_screen(o, sizeof o, (const uint8_t *)"Made Up Net", 11) == 11 && !strcmp(o, "Made Up Net"));   // its case kept
    CHECK(fp_screen(o, sizeof o, (const uint8_t *)"Caf\xC3\xA9 \xF0\xA0\x80\x80!", 11) == 7 && !strcmp(o, "Caf? ?!"));
    CHECK(fp_screen(o, sizeof o, (const uint8_t *)"\xE9\x01\x7f\n", 4) == 4 && !strcmp(o, "????"));
    CHECK(fp_screen(o, sizeof o, (const uint8_t *)"\xE2\x82\xAC", 3) == 1 && !strcmp(o, "?"));
    std::string q(32, '"');
    CHECK(fp_screen(o, sizeof o, (const uint8_t *)q.data(), 32) == 32 && strlen(o) == 32);
    CHECK(fp_text(o, sizeof o, (const uint8_t *)"Made \"Up\" Net\\", 14) == 14 && !strcmp(o, "Made \"Up\" Net\\"));   // as typed
    CHECK(fp_text(o, sizeof o, (const uint8_t *)"Caf\xC3\xA9", 5) == 5 && !strcmp(o, "Caf\xC3\xA9"));
    CHECK(fp_text(o, sizeof o, (const uint8_t *)"a\nb\rc\x01\xE9", 7) == 7 && !strcmp(o, "a?b?c??"));
    const uint8_t nul[] = { 'x', 0, 'y' };
    CHECK(fp_text(o, sizeof o, nul, 3) == 3 && !strcmp(o, "x?y"));
    // never longer than the name, and only printable ASCII on the panel
    for (const std::string &nm : tricky()) {
        size_t n = nm.size() > 32 ? 32 : nm.size();
        size_t k = fp_screen(o, sizeof o, (const uint8_t *)nm.data(), n);
        bool ascii = true;
        for (size_t i = 0; i < k; i++) ascii &= o[i] >= 0x20 && o[i] < 0x7F;
        CHECK(k <= n && k >= 1 && ascii && strlen(o) == k);
        k = fp_text(o, sizeof o, (const uint8_t *)nm.data(), n);
        bool line = true, utf8 = true;
        for (size_t i = 0; i < k; i++) line &= (unsigned char)o[i] >= 0x20 && o[i] != 0x7F;
        for (size_t i = 0; i < k;) {
            size_t l = utf8_len((const unsigned char *)o + i, k - i);
            if (!l) { utf8 = false; break; }
            i += l;
        }
        CHECK(k <= n && line && utf8 && strlen(o) == k);   // one line of UTF-8 text, no longer than the name
    }
    char tiny[4];
    CHECK(fp_screen(tiny, sizeof tiny, (const uint8_t *)"abcdef", 6) == 3 && !strcmp(tiny, "abc"));
    CHECK(fp_text(tiny, sizeof tiny, (const uint8_t *)"ab\xC3\xA9", 4) == 2 && !strcmp(tiny, "ab"));   // never half a character
}

// ------------------------------------------------------------------- the key
static void testKey()
{
    char k[18], k2[18];
    fp_name_t t = name_of("Made Up Net"), none;
    memset(&none, 0, sizeof none);
    fp_key(&t, k);
    CHECK(strlen(k) == 17 && k[0] == 'P' && !strchr(k, ':'));
    bool hex = true;
    for (int i = 1; i < 17; i++) hex &= digit(k[i]) || (k[i] >= 'A' && k[i] <= 'F');
    CHECK(hex);
    fp_key(&t, k2);
    CHECK(!strcmp(k, k2));                                 // the same name, the same key
    fp_key(&none, k);
    CHECK(k[0] == 0);
    fp_key(nullptr, k);
    CHECK(k[0] == 0);
    // one key a name: every name of one byte and of two, every length of NULs, and a crowd of
    // made-up ones (any two the same name count once)
    std::set<std::string> keys, names;
    fp_name_t n;
    auto add = [&]() {
        fp_key(&n, k);
        keys.insert(k);
        names.insert(std::string((const char *)n.b, n.n));
    };
    for (int a = 0; a < 256; a++) {
        n.n = 1;
        n.b[0] = (uint8_t)a;
        add();
        for (int b = 0; b < 256; b++) {
            n.n = 2;
            n.b[0] = (uint8_t)a;
            n.b[1] = (uint8_t)b;
            add();
        }
    }
    memset(n.b, 0, sizeof n.b);
    for (int len = 1; len <= 32; len++) {
        n.n = (uint8_t)len;
        add();
    }
    uint32_t r = 12345;
    for (int i = 0; i < 50000; i++) {
        r = r * 1103515245u + 12345u;
        n.n = (uint8_t)(1 + (r >> 16) % 32);
        for (int j = 0; j < n.n; j++) {
            r = r * 1103515245u + 12345u;
            n.b[j] = (uint8_t)(r >> 16);
        }
        add();
    }
    CHECK(names.size() > 100000 && keys.size() == names.size());
}

// ------------------------------------------------------------------- the lines
static void testLines()
{
    const uint8_t sa[6] = { 0xDA, 0xA1, 0x19, 0x00, 0x00, 0x01 };   // made up, locally administered
    fp_name_t t = name_of("Made Up Net"), none;
    memset(&none, 0, sizeof none);
    char l[FP_LINE_MAX];
    int n = fp_fmt_probe(l, sizeof l, &t, sa, -61, 6);
    const char *want = "FOXPROBE {\"ssid\":\"Made Up Net\",\"mac\":\"DA:A1:19:00:00:01\",\"rssi\":-61,\"ch\":6}\n";
    CHECK(!strcmp(l, want) && n == (int)strlen(want));
    dump(l);
    std::string ss;
    CHECK(probe_line_ok(std::string(l, (size_t)n - 1), &ss) && ss == "Made Up Net");
    CHECK(fp_fmt_probe(l, sizeof l, &none, sa, -61, 6) == 0 && l[0] == 0);
    CHECK(fp_fmt_probe(l, sizeof l, &t, nullptr, -61, 6) == 0 && l[0] == 0);
    CHECK(fp_fmt_probe(l, 0, &t, sa, -61, 6) == 0);
    // cut short: at every size, all of it or nothing, never a byte past the end
    for (size_t cap = 1; cap <= strlen(want) + 2; cap++) {
        std::vector<char> b(cap + 8, '#');
        int k = fp_fmt_probe(b.data(), cap, &t, sa, -61, 6);
        bool past = false;
        for (size_t i = cap; i < cap + 8; i++) past |= b[i] != '#';
        CHECK(!past && (k == 0 ? b[0] == 0 && cap <= strlen(want) : !strcmp(b.data(), want)));
    }
    // every made-up name, every channel kind, the signal's ends: JSON, the name read back
    const unsigned chans[] = { 1, 6, 13, 14, 36, 149, 165, 177 };
    const int sigs[] = { -1, -30, -61, -95, -127 };
    int lines = 0;
    for (const std::string &nm : tricky()) {
        fp_name_t p;
        fp_from_text(&p, nm.data(), nm.size() > 32 ? 32 : nm.size());
        for (unsigned ch : chans)
            for (int r : sigs) {
                uint8_t a[6] = { (uint8_t)(0x02 | (lines & 0xF0)), 0x11, 0x22, (uint8_t)lines, (uint8_t)ch, (uint8_t)-r };
                int k = fp_fmt_probe(l, sizeof l, &p, a, r, ch);
                CHECK(k > 0 && l[k - 1] == '\n');
                std::string got;
                CHECK(probe_line_ok(std::string(l, (size_t)k - 1), &got) && got == reads_as(p.b, p.n));
                if (lines % 7 == 0) dump(l);
                lines++;
            }
    }
    CHECK(lines == 20 * 8 * 5);
    // the longest line fits its buffer
    fp_name_t e;
    std::string e32(32, '\xE9');
    fp_from_text(&e, e32.data(), 32);
    CHECK(fp_fmt_probe(l, sizeof l, &e, sa, -127, 177) > 0);
    dump(l);

    // the FOX line: exactly as it always was with no probe hunt
    char f[FP_FOX_MAX];
    fp_fox_t x = { "AA:BB:CC:00:00:01", -61, 800, true, true, false, "continuous", nullptr, "", -1 };
    n = fp_fmt_fox(f, sizeof f, &x);
    want = "FOX {\"target\":\"AA:BB:CC:00:00:01\",\"rssi\":-61,\"ago\":800,\"tracking\":true,\"buzzer\":true,\"led\":false,"
           "\"sweep\":\"continuous\"}\n";
    CHECK(!strcmp(f, want) && n == (int)strlen(want));
    CHECK(fox_line_ok(std::string(f, (size_t)n - 1), false));
    dump(f);
    fp_fox_t y = { "", 0, 0, false, false, true, "once", nullptr, "", -1 };
    n = fp_fmt_fox(f, sizeof f, &y);
    want = "FOX {\"target\":\"\",\"rssi\":0,\"ago\":0,\"tracking\":false,\"buzzer\":false,\"led\":true,\"sweep\":\"once\"}\n";
    CHECK(!strcmp(f, want) && fox_line_ok(std::string(f, (size_t)n - 1), false));
    dump(f);
    y.probe = &none;                                       // a name of no bytes is no probe hunt
    n = fp_fmt_fox(f, sizeof f, &y);
    CHECK(!strcmp(f, want));
    // a probe hunt: the three keys after the others, none heard yet, then one heard
    fp_fox_t z = { "", 0, 0, false, true, true, "continuous", &t, "", -1 };
    n = fp_fmt_fox(f, sizeof f, &z);
    want = "FOX {\"target\":\"\",\"rssi\":0,\"ago\":0,\"tracking\":false,\"buzzer\":true,\"led\":true,\"sweep\":\"continuous\","
           "\"probe\":\"Made Up Net\",\"pmac\":\"\",\"pago\":-1}\n";
    CHECK(!strcmp(f, want) && n == (int)strlen(want));
    std::string pn;
    CHECK(fox_line_ok(std::string(f, (size_t)n - 1), true, &pn) && pn == "Made Up Net");
    dump(f);
    fp_fox_t w = { "", -70, 1200, true, true, true, "once", &t, "DA:A1:19:00:00:01", 1200 };
    n = fp_fmt_fox(f, sizeof f, &w);
    want = "FOX {\"target\":\"\",\"rssi\":-70,\"ago\":1200,\"tracking\":true,\"buzzer\":true,\"led\":true,\"sweep\":\"once\","
           "\"probe\":\"Made Up Net\",\"pmac\":\"DA:A1:19:00:00:01\",\"pago\":1200}\n";
    CHECK(!strcmp(f, want) && fox_line_ok(std::string(f, (size_t)n - 1), true));
    dump(f);
    w.pago = -5;                                           // never under -1
    n = fp_fmt_fox(f, sizeof f, &w);
    CHECK(strstr(f, "\"pago\":-1}") != nullptr);
    // every made-up name in it; the longest fits its buffer; cut short at every size, all or nothing
    for (const std::string &nm : tricky()) {
        fp_name_t p;
        fp_from_text(&p, nm.data(), nm.size() > 32 ? 32 : nm.size());
        fp_fox_t v = { "", -88, 4294967295ul, false, false, false, "continuous", &p, "02:11:22:33:44:55", 2147483647L };
        n = fp_fmt_fox(f, sizeof f, &v);
        std::string got;
        CHECK(n > 0 && fox_line_ok(std::string(f, (size_t)n - 1), true, &got) && got == reads_as(p.b, p.n));
        dump(f);
    }
    fp_fox_t big = { "AA:BB:CC:DD:EE:FF", -127, 4294967295ul, true, true, true, "continuous", &e, "AA:BB:CC:DD:EE:FF", 2147483647L };
    n = fp_fmt_fox(f, sizeof f, &big);
    CHECK(n > 0 && n < FP_FOX_MAX);
    std::string whole(f);
    for (size_t cap = 1; cap <= whole.size() + 2; cap++) {
        std::vector<char> b(cap + 8, '#');
        int k = fp_fmt_fox(b.data(), cap, &big);
        bool past = false;
        for (size_t i = cap; i < cap + 8; i++) past |= b[i] != '#';
        CHECK(!past && (k == 0 ? b[0] == 0 && cap <= whole.size() : whole == b.data()));
    }
    CHECK(fp_fmt_fox(f, sizeof f, nullptr) == 0 && f[0] == 0);
}

// ------------------------------------------------------------------- the track
static ft_fix_t fixAt(double east, double north)
{
    const double lat0 = -45.0, lon0 = -140.0;            // the South Pacific, no land
    ft_fix_t f;
    f.lat7 = (int32_t)lround((lat0 + north / 110540.0) * 1e7);
    f.lon7 = (int32_t)lround((lon0 + east / (111320.0 * cos(lat0 * M_PI / 180.0))) * 1e7);
    f.acc = 3.0f;
    f.gsrc = FT_GPS_PHONE;
    return f;
}

static void testTrack()
{
    CHECK(!strcmp(ft_kind_name(FT_PROBE), "probe") && FT_PROBE == FT_KINDS - 1);
    static ft_pt_t ring[64];
    ft_track_t t;
    ft_init(&t, ring, 64);
    ft_hunt(&t, 31);
    // a second's probe requests: their mean in mW, the strongest, how many, "probe"
    ft_acc_t a;
    memset(&a, 0, sizeof a);
    ft_acc_add(&a, FT_PROBE, -60);
    ft_acc_add(&a, FT_PROBE, -70);
    ft_acc_add(&a, FT_PROBE, 0);                           // no RSSI: left out
    ft_fix_t f = fixAt(10, 20);
    CHECK(ft_close(&t, &a, 10000, &f));
    const ft_pt_t *p = ft_at(&t, 0);
    CHECK(p && p->kind == FT_PROBE && p->rssi == -63 && p->max == -60 && p->n == 2);
    char l[256];
    int n = ft_fmt_pt(l, sizeof l, t.h, p, 12000);
    CHECK(n > 0 && strstr(l, "\"src\":\"probe\",\"rssi\":-63,\"max\":-60,\"n\":2,") != nullptr);
    char est[400];
    ft_fmt_est(est, sizeof est, &t, nullptr, 12000);
    CHECK(strstr(est, "FOXEST {\"h\":31,\"n\":1,\"src\":\"probe\",") == est);
    // a walk past a made-up phone at (25, 10): Wi-Fi's prior at 1 m (-40), as an access point's
    ft_hunt(&t, 32);
    for (int s = 0; s < 40; s++) {
        ft_acc_t b;
        memset(&b, 0, sizeof b);
        double r = hypot(s - 25.0, 10.0);
        ft_acc_add(&b, FT_PROBE, (int)lround(-40 - 27 * log10(r)));
        ft_fix_t g = fixAt(s, 0);
        ft_close(&t, &b, 1000u * (uint32_t)s, &g);
    }
    static ft_fit_t fit;
    CHECK(t.n == 40 && ft_fit_begin(&fit, &t, FT_PROBE, 0) && fit.p0p == -40.0f);
    CHECK(ft_fit_begin(&fit, &t, FT_BLE, 0) && fit.p0p == -59.0f);
}

int main(int argc, char **argv)
{
    if (argc > 1) s_out = fopen(argv[1], "w");
    testName();
    testMatch();
    testJson();
    testShown();
    testKey();
    testLines();
    testTrack();
    if (s_out) fclose(s_out);
    printf("%d checks, %d failed, %d lines read as JSON\n", checks, fails, s_read);
    return fails ? 1 : 0;
}
