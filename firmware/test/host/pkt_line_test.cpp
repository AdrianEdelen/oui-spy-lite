// Host test of pkt_line.h: the capture's PKT lines put together. A Bluetooth packet's line carries
// its kind, its address, its name (its own, or the one its sender gave before) and its bytes, is
// JSON-shaped and never runs past its buffer, whatever the packet holds: names with quotes,
// backslashes and control bytes, structures that run past the end, extended adverts of 255 bytes,
// lines too short for the bytes. pkt_add never lets a line's length pass its end, however much
// was asked, so the next field's room never wraps.
//
//   c++ -std=gnu++17 -I lib/recon_shell/src test/host/pkt_line_test.cpp (test/host/run_tests.sh)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "pkt_line.h"

static int fails, checks;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

static const uint8_t kMac[6] = { 0x7F, 0x47, 0x00, 0x1F, 0x67, 0xFF };

static std::vector<uint8_t> unhex(const char *h)
{
    std::vector<uint8_t> v;
    for (size_t i = 0; h[i] && h[i + 1]; i += 2) {
        char b[3] = { h[i], h[i + 1], 0 };
        v.push_back((uint8_t)strtoul(b, nullptr, 16));
    }
    return v;
}

static std::string hex(const std::vector<uint8_t> &v)
{
    static const char hx[] = "0123456789ABCDEF";
    std::string s;
    for (uint8_t b : v) s += hx[b >> 4], s += hx[b & 15];
    return s;
}

/* A field's value in a line: what follows "key":" up to the next unescaped quote ("" when not there). */
static std::string field(const char *line, const char *key)
{
    std::string k = std::string("\"") + key + "\":\"";
    const char *p = strstr(line, k.c_str());
    if (!p) return "";
    p += k.size();
    std::string v;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        v += *p++;
    }
    return v;
}

/* JSON-shaped: one object after "PKT ", every string closed, nothing after the brace, only
 * printable ASCII. */
static bool shaped(const char *line)
{
    if (strncmp(line, "PKT {", 5)) return false;
    size_t n = strlen(line);
    if (!n || line[n - 1] != '}') return false;
    bool in = false;
    int depth = 0;
    for (size_t i = 4; i < n; i++) {
        unsigned char c = (unsigned char)line[i];
        if (c < 0x20 || c > 0x7e) return false;
        if (in) {
            if (c == '\\') i++;
            else if (c == '"') in = false;
        } else if (c == '"') in = true;
        else if (c == '{') depth++;
        else if (c == '}') {
            if (--depth == 0 && i != n - 1) return false;
        }
    }
    return !in && depth == 0;
}

/* A line built in a buffer of [cap] with guard bytes after it: none may change. */
static const char *g_kind = "adv", *g_known = "";
static std::string build(size_t cap, const std::vector<uint8_t> &adv, bool rnd = true, char *name = nullptr, size_t nameCap = 0,
                         int *len = nullptr)
{
    std::vector<char> buf(cap + 32, (char)0xA5);
    int n = pkt_ble_line(buf.data(), cap, 37, -83, g_kind, kMac, rnd, adv.data(), (uint16_t)adv.size(), g_known, name, nameCap);
    for (size_t i = cap; i < cap + 32; i++) CHECK(buf[i] == (char)0xA5);
    CHECK(n >= 0 && (size_t)n < cap);
    CHECK(strlen(buf.data()) == (size_t)n);
    if (len) *len = n;
    return std::string(buf.data());
}

int main()
{
    /* the screenshot's advert: a random address, 31 bytes of Apple company data with no name */
    auto apple = unhex("1EFF4C001219106D5EF1C3A8B4E2D7F6A9C0B1D2E3F4A5B6C7D8E9F0A1B2C3");
    CHECK(apple.size() == 31);
    char name[33] = "junk";
    std::string l = build(400, apple, true, name, sizeof name);
    CHECK(shaped(l.c_str()));
    CHECK(l.find("\"r\":\"ble\",\"ch\":37,\"rssi\":-83,\"t\":\"adv\",\"sa\":\"7F:47:00:1F:67:FF\",\"rnd\":1") != std::string::npos);
    CHECK(field(l.c_str(), "adv") == hex(apple));
    CHECK(l.find("\"len\":31}") != std::string::npos);
    CHECK(field(l.c_str(), "ssid").empty());
    CHECK(name[0] == 0);                                      /* no name: the screen's row has none */

    /* a public address says no rnd */
    l = build(400, apple, false);
    CHECK(l.find("\"rnd\"") == std::string::npos);
    CHECK(shaped(l.c_str()));

    /* an advert and its scan response (62 bytes) with a complete name: all of it, the name too */
    auto named = unhex("0201060AFF4C0010050B1C6E2B3F0E094F55492053505920526563"
                       "6F6E0303AAFE1116AAFE10F803676F6F676C6507");
    while (named.size() < 62) named.push_back(0);
    l = build(400, named, true, name, sizeof name);
    CHECK(shaped(l.c_str()));
    CHECK(field(l.c_str(), "ssid") == "OUI SPY Recon");
    CHECK(strcmp(name, "OUI SPY Recon") == 0);
    CHECK(field(l.c_str(), "adv") == hex(named));
    CHECK(l.find("\"len\":62}") != std::string::npos);

    /* a short name (0x08) when there is no complete one */
    l = build(400, unhex("020106050841424344"));
    CHECK(field(l.c_str(), "ssid") == "ABCD");

    /* a scan response says so; a packet with no name goes under the one its sender gave before,
     * as it was kept (escaped already); its own wins over that */
    g_kind = "scan-rsp";
    l = build(400, unhex("050941424344"), true, name, sizeof name);
    CHECK(l.find("\"t\":\"scan-rsp\"") != std::string::npos);
    CHECK(field(l.c_str(), "ssid") == "ABCD");
    g_kind = "adv";
    char kept[33];
    CHECK(pkt_ble_name(unhex("0709225C41424344").data(), 8, kept, sizeof kept));
    g_known = kept;
    l = build(400, apple, true, name, sizeof name);
    CHECK(shaped(l.c_str()));
    CHECK(l.find("\"t\":\"adv\"") != std::string::npos);
    CHECK(field(l.c_str(), "ssid") == "\"\\ABCD");
    CHECK(strcmp(name, kept) == 0);
    CHECK(field(l.c_str(), "adv") == hex(apple));
    l = build(400, unhex("020106050841424344"), true, name, sizeof name);
    CHECK(field(l.c_str(), "ssid") == "ABCD");
    CHECK(strcmp(name, "ABCD") == 0);
    g_known = nullptr;                                        /* none kept at all */
    l = build(400, apple);
    CHECK(shaped(l.c_str()) && field(l.c_str(), "ssid").empty());
    g_known = "";

    /* quotes, backslashes and control bytes in a name: escaped or dots, the line still JSON */
    auto nasty = unhex("0B09225C0A41FF7F42437D7B");
    l = build(400, nasty, true, name, sizeof name);
    CHECK(shaped(l.c_str()));
    CHECK(field(l.c_str(), "ssid") == std::string("\"\\.A..BC}{"));
    CHECK(field(l.c_str(), "adv") == hex(nasty));

    /* a name longer than 32 bytes: its first 32, the screen's row its first 32 characters */
    std::vector<uint8_t> longName = { 0x29, 0x09 };
    for (int i = 0; i < 40; i++) longName.push_back((uint8_t)('a' + i % 26));
    l = build(400, longName, true, name, sizeof name);
    CHECK(field(l.c_str(), "ssid").size() == 32);
    CHECK(strlen(name) == 32);
    CHECK(shaped(l.c_str()));

    /* a structure that runs past the end: the read stops, no name, the bytes still go */
    auto torn = unhex("02010614094142");
    l = build(400, torn);
    CHECK(shaped(l.c_str()));
    CHECK(field(l.c_str(), "ssid").empty());
    CHECK(field(l.c_str(), "adv") == hex(torn));
    /* a zero length ends the structures */
    l = build(400, unhex("0201060005094142434445"));
    CHECK(field(l.c_str(), "ssid").empty());

    /* no bytes at all: no adv field, the line still whole */
    l = build(400, std::vector<uint8_t>());
    CHECK(shaped(l.c_str()));
    CHECK(l.find("\"adv\":") == std::string::npos);
    CHECK(l.find("\"len\":0}") != std::string::npos);

    /* an extended advert of 255 bytes with a 32-byte name full of quotes: as many whole bytes as
     * fit, the length the whole one's, the line inside its 400 bytes */
    std::vector<uint8_t> ext = { 0x21, 0x09 };
    for (int i = 0; i < 32; i++) ext.push_back('"');
    while (ext.size() < 255) ext.push_back((uint8_t)ext.size());
    int n = 0;
    l = build(400, ext, true, name, sizeof name, &n);
    CHECK(shaped(l.c_str()));
    std::string a = field(l.c_str(), "adv");
    CHECK(a.size() % 2 == 0 && a.size() >= 2 * 100);
    CHECK(a == hex(ext).substr(0, a.size()));
    CHECK(l.find("\"len\":255}") != std::string::npos);
    CHECK(field(l.c_str(), "ssid") == std::string(32, '"'));

    /* every buffer size from nothing at all: never past the end, JSON whenever the line closes */
    for (size_t cap = 1; cap <= 420; cap++) {
        std::vector<char> buf(cap + 32, (char)0xA5);
        int k = pkt_ble_line(buf.data(), cap, 37, -100, "scan-rsp", kMac, true, ext.data(), (uint16_t)ext.size(), name, name, sizeof name);
        bool guard = true;
        for (size_t i = cap; i < cap + 32; i++) guard = guard && buf[i] == (char)0xA5;
        CHECK(guard);
        CHECK(k >= 0 && (size_t)k <= cap - 1);
        CHECK(strlen(buf.data()) == (size_t)k);
        if (buf[k ? k - 1 : 0] == '}') CHECK(shaped(buf.data()));
        /* from a small line on, it always closes: the name and the bytes give way to the end */
        if (cap >= 120) CHECK(buf[k - 1] == '}');
    }

    /* pkt_add: a field too long for the line is cut, the length stays inside, later ones add
     * nothing; a negative or out-of-range start comes back inside */
    char small[16];
    int m = pkt_add(small, sizeof small, 0, "%s", "0123456789");
    CHECK(m == 10 && strcmp(small, "0123456789") == 0);
    m = pkt_add(small, sizeof small, m, "%s", "ABCDEFGHIJ");
    CHECK(m == 15 && strlen(small) == 15);
    m = pkt_add(small, sizeof small, m, "%s", "more");
    CHECK(m == 15 && strlen(small) == 15);
    CHECK(pkt_add(small, sizeof small, 400, "x") == 15);
    CHECK(pkt_add(small, sizeof small, -5, "ab") == 2 && strcmp(small, "ab") == 0);
    CHECK(pkt_add(small, 0, 0, "ab") == 0);

    /* pkt_add_hex: whole bytes only, the room kept after it, nothing when one byte won't fit */
    char h[32];
    const uint8_t b5[5] = { 0x01, 0x23, 0x45, 0x67, 0x89 };
    strcpy(h, "X");
    int e = pkt_add_hex(h, sizeof h, 1, "adv", b5, 5, 4);
    CHECK(strcmp(h, "X,\"adv\":\"0123456789\"") == 0 && e == (int)strlen(h));
    CHECK(sizeof h - e >= 4);
    strcpy(h, "X");
    e = pkt_add_hex(h, 22, 1, "adv", b5, 5, 4);               /* 21 left: 4 bytes and the 4 kept */
    CHECK(strcmp(h, "X,\"adv\":\"01234567\"") == 0 && 22 - e == 4);
    strcpy(h, "X");
    e = pkt_add_hex(h, 21, 1, "adv", b5, 5, 4);               /* one less: 3 bytes */
    CHECK(strcmp(h, "X,\"adv\":\"012345\"") == 0 && 21 - e >= 4);
    strcpy(h, "X");
    e = pkt_add_hex(h, 14, 1, "adv", b5, 5, 4);               /* not one byte fits: nothing */
    CHECK(e == 1 && strcmp(h, "X") == 0);
    e = pkt_add_hex(h, sizeof h, 1, "adv", b5, 0, 4);         /* no bytes: nothing */
    CHECK(e == 1);

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
