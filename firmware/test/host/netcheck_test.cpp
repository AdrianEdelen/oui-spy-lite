// Host test of netcheck_core.h, FREEDRIVER's pure parts (link_proto.h LINK_SCAN_NET): beacons read for
// an open network, its channel (the DS element's, else the HT Operation element's, as on 5 GHz) and its
// Interworking element (open, WEP, WPA, WPA2, OWE, hidden, a name cut short, elements running past the
// frame); the open networks heard (the same BSSID kept in its slot, a free slot, the oldest given up); the
// checks (due, one that led nowhere again after 5 minutes at most, forgotten); the next network to check
// (strongest first, a portal its beacon names last, another access point of a name just checked after them
// all, not too weak, not out of earshot, not hidden, not checked lately); the one a person pressed (too weak
// and just checked as well); how long a check and each of its steps may take, standing, at every speed, with
// none said, and as the car drives off or stops in the middle of one; one cut short as we drove past it, tried
// again soon and less soon each time; which failed joins are tried again; the name a join gives the network, random; the
// scan's turn between checks, three quarters of the time beside a wardrive; what a failed join does not undo; hex; a DNS
// question and answers (compressed names, a CNAME before the A records, no such name, the wrong id, cut
// short, pointers in a loop); local addresses; HTTP heads (204, a redirect, a page, LF alone, a head not all
// in, a long Location); the hosts URLs and portal pages name; each page's verdicts (half a page says
// nothing), which page is asked for next and what they come to, for every answer; the lines (whole JSON under
// the link's 255 bytes at their longest, printed for run_tests.sh to read back as JSON); the screen's order,
// and which access points are one network.
//
//   c++ -std=gnu++17 -I lib/recon_shell/src test/host/netcheck_test.cpp (test/host/run_tests.sh)
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include "netcheck_core.h"

static int fails, checks;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

/* ------------------------------------------------------------ frames */
struct Frame {
    std::vector<uint8_t> b;
    explicit Frame(uint8_t subtype = 0x80, bool privacy = false)
    {
        b.assign(36, 0);
        b[0] = subtype;
        const uint8_t bssid[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
        memset(&b[4], 0xff, 6);                  /* to everyone */
        memcpy(&b[10], bssid, 6);
        memcpy(&b[16], bssid, 6);
        b[32] = 0x64;                            /* 100 TU */
        b[34] = 0x01 | (privacy ? 0x10 : 0);     /* ESS, Privacy */
    }
    Frame &ie(uint8_t id, std::vector<uint8_t> v)
    {
        b.push_back(id);
        b.push_back((uint8_t)v.size());
        b.insert(b.end(), v.begin(), v.end());
        return *this;
    }
    Frame &ssid(const char *s) { return ie(0, std::vector<uint8_t>(s, s + strlen(s))); }
    Frame &ds(uint8_t ch) { return ie(3, { ch }); }
    Frame &ht(uint8_t ch) { return ie(61, { ch, 0x05, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }); }
    Frame &rsn(std::vector<uint8_t> akm = { 0x00, 0x0f, 0xac, 0x02 })
    {
        std::vector<uint8_t> v = { 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00, 0x00, 0x0f, 0xac, 0x04, 0x01, 0x00 };
        v.insert(v.end(), akm.begin(), akm.end());
        v.push_back(0x00), v.push_back(0x00);
        return ie(48, v);
    }
    Frame &iw(uint8_t opts) { return ie(107, { opts }); }
    Frame &iw_full(uint8_t opts) { return ie(107, { opts, 0x02, 0x00, 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }); }
    Frame &wpa() { return ie(221, { 0x00, 0x50, 0xf2, 0x01, 0x01, 0x00 }); }
    Frame &wps() { return ie(221, { 0x00, 0x50, 0xf2, 0x04, 0x10, 0x4a }); }
    int len() const { return (int)b.size(); }
};

static void test_bss(void)
{
    nc_bss_t s;
    {
        Frame f;                                  /* 5 GHz: no DS element, the HT Operation's primary channel */
        f.ssid("Mall").ht(149);
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && s.open && s.ch == 149);
        Frame g;                                  /* both: the DS element's word, whichever comes first */
        g.ssid("Mall").ht(9).ds(6);
        CHECK(nc_bss_parse(g.b.data(), g.len(), &s) && s.ch == 6);
        Frame h;
        h.ssid("Mall").ds(6).ht(9);
        CHECK(nc_bss_parse(h.b.data(), h.len(), &s) && s.ch == 6);
        Frame e;
        e.ssid("Mall").ie(61, {});                /* an empty one: nothing */
        CHECK(nc_bss_parse(e.b.data(), e.len(), &s) && s.ch == 0);
    }
    {
        Frame f;
        f.ssid("Cafe Guest").ds(6).wps();
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s));
        CHECK(s.open == 1 && s.hidden == 0 && s.ssid_len == 10 && !memcmp(s.ssid, "Cafe Guest", 10));
        CHECK(s.ch == 6 && s.iw == -1);
        CHECK(s.bssid[0] == 0x02 && s.bssid[5] == 0x55);
    }
    {
        Frame f(0x50);                            /* a probe response */
        f.ssid("Library").ds(11).iw(0x13);        /* free public, Internet */
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s));
        CHECK(s.open && s.ch == 11 && s.iw == 0x13);
        CHECK((s.iw & NC_IW_INET) && !(s.iw & NC_IW_ASRA) && (s.iw & 15) == 3);
        CHECK(nc_iw_says(s.iw) == NC_NONE);
    }
    {
        Frame f;
        f.ssid("Hotel").iw_full(0x32);            /* paid public, Internet, ASRA; venue and HESSID */
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && s.iw == 0x32 && s.ch == 0);
        CHECK(nc_iw_says(s.iw) == NC_PORTAL);
    }
    {
        Frame f;
        f.ssid("Printer").iw(0x04);               /* personal device, no Internet */
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && nc_iw_says(s.iw) == NC_NOUPLINK);
    }
    {
        Frame f(0x80, true);                      /* WEP: Privacy, no RSN */
        f.ssid("Old");
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && !s.open);
    }
    {
        Frame f(0x80, true);
        f.ssid("Home").rsn();                     /* WPA2-PSK */
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && !s.open);
    }
    {
        Frame f(0x80, false);                     /* RSN with the Privacy bit clear (a broken AP): not open */
        f.ssid("Odd").rsn();
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && !s.open);
    }
    {
        Frame f(0x80, true);
        f.ssid("Enhanced").rsn({ 0x00, 0x0f, 0xac, 0x12 });   /* OWE: encrypted, not checked */
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && !s.open);
    }
    {
        Frame f(0x80, true);
        f.ssid("WPA1").wpa();
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && !s.open);
    }
    {
        Frame f;
        f.ie(0, {});                              /* hidden: no name */
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && s.open && s.hidden);
        Frame g;
        g.ie(0, { 0, 0, 0, 0, 0 });               /* hidden: zeros */
        CHECK(nc_bss_parse(g.b.data(), g.len(), &s) && s.hidden && s.ssid_len == 5);
    }
    {
        Frame f;
        f.ssid("x").ds(1);
        f.b.push_back(48);                        /* an element running past the end: ignored */
        f.b.push_back(40);
        f.b.push_back(1);
        CHECK(nc_bss_parse(f.b.data(), f.len(), &s) && s.open && s.ch == 1);
    }
    {
        uint8_t data[34] = { 0x80 };
        CHECK(!nc_bss_parse(data, sizeof data, &s));            /* too short */
        Frame f(0x40);                            /* a probe request is not one */
        f.ssid("x");
        CHECK(!nc_bss_parse(f.b.data(), f.len(), &s));
        Frame g;
        std::vector<uint8_t> long_name(33, 'a');
        g.ie(0, long_name).ds(3);                 /* a name over 32: not taken */
        CHECK(nc_bss_parse(g.b.data(), g.len(), &s) && s.hidden && s.ch == 3);
    }
}

/* ------------------------------------------------------------- tables */
static nc_bss_t mk(int i, int8_t iw = -1, bool open = true, bool hidden = false)
{
    nc_bss_t b;
    memset(&b, 0, sizeof b);
    b.bssid[0] = 0x02;
    b.bssid[4] = (uint8_t)(i >> 8);
    b.bssid[5] = (uint8_t)i;
    int n = snprintf((char *)b.ssid, sizeof b.ssid, "net%d", i);
    b.ssid_len = hidden ? 0 : (uint8_t)n;
    b.hidden = hidden;
    b.open = open;
    b.iw = iw;
    b.ch = (uint8_t)(1 + i % 11);
    return b;
}

static void test_seen(void)
{
    nc_seen_t t[4];
    memset(t, 0, sizeof t);
    nc_bss_t a = mk(1), b = mk(2), c = mk(3), d = mk(4), e = mk(5);
    CHECK(nc_seen_put(t, 4, &a, -50, 6, 1000) == 0);
    CHECK(nc_seen_put(t, 4, &b, -60, 6, 1100) == 1);
    CHECK(nc_seen_put(t, 4, &a, -45, 6, 1200) == 0 && t[0].rssi == -45 && t[0].ms == 1200);
    t[0].sentMs = 1200;
    CHECK(nc_seen_put(t, 4, &a, -44, 6, 1300) == 0 && t[0].sentMs == 1200);   /* told: kept */
    CHECK(nc_seen_put(t, 4, &c, -70, 1, 1400) == 2);
    CHECK(nc_seen_put(t, 4, &d, -70, 1, 1500) == 3);
    /* full: the one heard longest ago (b at 1100) gives up its slot, told afresh */
    t[1].sentMs = 1100;
    CHECK(nc_seen_put(t, 4, &e, -80, 1, 1600) == 1 && t[1].sentMs == 0 && t[1].b.bssid[5] == 5);
    t[3].ms = 0;                                  /* a freed slot is used before any is given up */
    CHECK(nc_seen_put(t, 4, &b, -60, 6, 1700) == 3);
    /* millis() wrapping: the one from before the wrap is the oldest */
    nc_seen_t w[2];
    memset(w, 0, sizeof w);
    nc_seen_put(w, 2, &a, -50, 6, 0xfffffff0u);
    nc_seen_put(w, 2, &b, -50, 6, 0x10u);
    CHECK(nc_seen_put(w, 2, &c, -50, 6, 0x20u) == 0);
    CHECK(nc_seen_ch(&w[0]) == c.ch);
    w[0].b.ch = 0;
    w[0].rxch = 149;
    CHECK(nc_seen_ch(&w[0]) == 149);              /* no DS element (5 GHz): where it was heard */
    CHECK(nc_seen_put(w, 0, &a, -50, 6, 1) == -1);
}

static nc_ck_t s_ck;

static void test_checks(void)
{
    memset(&s_ck, 0, sizeof s_ck);
    nc_bss_t a = mk(1), b = mk(2);
    const uint32_t retry = 30 * 60000u;
    CHECK(nc_ck_due(&s_ck, a.bssid, 5000, retry));
    nc_ck_put(&s_ck, &a, 5000, NC_INET);
    CHECK(!nc_ck_due(&s_ck, a.bssid, 5000 + retry - 1, retry));
    CHECK(nc_ck_due(&s_ck, a.bssid, 5000 + retry, retry));
    CHECK(nc_ck_due(&s_ck, b.bssid, 6000, retry));
    nc_ck_put(&s_ck, &b, 6000, NC_NOJOIN);   /* a failed join: again after 5 minutes */
    CHECK(!nc_ck_due(&s_ck, b.bssid, 6000 + NC_FAIL_RETRY_MS - 1, retry));
    CHECK(nc_ck_due(&s_ck, b.bssid, 6000 + NC_FAIL_RETRY_MS, retry));
    CHECK(!nc_ck_due(&s_ck, b.bssid, 6000 + 60000, 60000 * 2));              /* a shorter wait still holds */
    CHECK(nc_ck_due(&s_ck, b.bssid, 6000 + 120000, 60000 * 2));
    for (int res : { NC_NODHCP, NC_NOUPLINK }) {  /* no address, no internet: the same */
        nc_ck_put(&s_ck, &b, 7000, res);
        CHECK(!nc_ck_due(&s_ck, b.bssid, 7000 + NC_FAIL_RETRY_MS - 1, retry));
        CHECK(nc_ck_due(&s_ck, b.bssid, 7000 + NC_FAIL_RETRY_MS, retry));
    }
    nc_ck_put(&s_ck, &b, 7000, NC_PORTAL);        /* a portal: the whole wait */
    CHECK(!nc_ck_due(&s_ck, b.bssid, 7000 + retry - 1, retry) && nc_ck_due(&s_ck, b.bssid, 7000 + retry, retry));
    nc_ck_put(&s_ck, &a, 8000, NC_PORTAL);
    nc_ck_forget(&s_ck, a.bssid);
    CHECK(nc_ck_due(&s_ck, a.bssid, 8001, retry));
    nc_ck_forget(&s_ck, a.bssid);                 /* twice: nothing */
    /* across millis() wrapping */
    nc_ck_put(&s_ck, &a, 0xffffff00u, NC_INET);
    CHECK(!nc_ck_due(&s_ck, a.bssid, 0x100u, retry));
    CHECK(nc_key(a.bssid) != 0);
}

static void test_pick(void)
{
    memset(&s_ck, 0, sizeof s_ck);
    nc_seen_t t[8];
    memset(t, 0, sizeof t);
    const uint32_t now = 100000, retry = 1800000, fresh = 4000;
    nc_bss_t b0 = mk(0), b1 = mk(1, 0x33), b2 = mk(2), b3 = mk(3, 0x03), b4 = mk(4, -1, false), b5 = mk(5, -1, true, true);
    nc_seen_put(t, 8, &b0, -70, 1, now - 100);
    nc_seen_put(t, 8, &b1, -40, 6, now - 100);    /* loudest, but its beacon names a portal */
    nc_seen_put(t, 8, &b2, -60, 11, now - 100);
    nc_seen_put(t, 8, &b3, -30, 11, now - 100);   /* louder still, but does not vouch for the internet */
    nc_seen_put(t, 8, &b4, -20, 11, now - 100);   /* not open */
    nc_seen_put(t, 8, &b5, -20, 11, now - 100);   /* hidden */
    CHECK(nc_pick(t, 8, &s_ck, now, -75, retry, fresh) == 2);
    nc_ck_put(&s_ck, &b2, now, NC_INET);
    CHECK(nc_pick(t, 8, &s_ck, now, -75, retry, fresh) == 0);
    CHECK(nc_pick(t, 8, &s_ck, now, -65, retry, fresh) == 3);                 /* -70 too weak: the unsure one */
    nc_ck_put(&s_ck, &b0, now, NC_NOUPLINK);
    CHECK(nc_pick(t, 8, &s_ck, now, -75, retry, fresh) == 3);                 /* after the rest, before a portal */
    nc_ck_put(&s_ck, &b3, now, NC_INET);
    CHECK(nc_pick(t, 8, &s_ck, now, -75, retry, fresh) == 1);
    nc_ck_put(&s_ck, &b1, now, NC_PORTAL);
    CHECK(nc_pick(t, 8, &s_ck, now, -75, retry, fresh) == -1);
    CHECK(nc_pick(t, 8, &s_ck, now + retry, -75, retry, fresh) == -1);        /* all out of earshot by then */
    for (auto &s : t)
        if (s.ms) s.ms = now + retry;
    CHECK(nc_pick(t, 8, &s_ck, now + retry, -75, retry, fresh) == 2);         /* heard again, due again */
    CHECK(nc_pick(t, 8, &s_ck, now + retry + fresh + 1, -75, retry, fresh) == -1);
    CHECK(nc_pick(t, 0, &s_ck, now, -75, retry, fresh) == -1);
}

/* A mall's access points, all of one name: once one was joined and told of, the others wait for every other
 * name, a portal's too, and are still checked when nothing else is due; one that could not be joined puts
 * none of them off. */
static void test_same_name(void)
{
    memset(&s_ck, 0, sizeof s_ck);
    nc_seen_t t[4];
    memset(t, 0, sizeof t);
    const uint32_t now = 10000000, retry = 1800000, fresh = 4000;
    nc_bss_t m1 = mk(1), m2 = mk(2), o = mk(3, 0x33);
    memcpy(m1.ssid, "Mall", 4), m1.ssid_len = 4;
    memcpy(m2.ssid, "Mall", 4), m2.ssid_len = 4;
    nc_seen_put(t, 4, &m1, -40, 1, now);
    nc_seen_put(t, 4, &m2, -45, 6, now);
    nc_seen_put(t, 4, &o, -74, 11, now);          /* faint, and its beacon names a portal */
    CHECK(nc_pick(t, 4, &s_ck, now, -80, retry, fresh) == 0);
    nc_ck_put(&s_ck, &m1, now, NC_NOJOIN);
    CHECK(!nc_name_known(&s_ck, &m2, now) && nc_pick(t, 4, &s_ck, now, -80, retry, fresh) == 1);
    for (int res : { NC_INET, NC_PORTAL, NC_NOUPLINK }) {
        nc_ck_put(&s_ck, &m1, now, res);
        CHECK(nc_name_known(&s_ck, &m2, now) && !nc_name_known(&s_ck, &o, now));
        CHECK(nc_pick(t, 4, &s_ck, now, -80, retry, fresh) == 2);
        CHECK(nc_name_known(&s_ck, &m2, now + NC_SAME_MS - 1) && !nc_name_known(&s_ck, &m2, now + NC_SAME_MS));
    }
    nc_ck_put(&s_ck, &o, now, NC_PORTAL);
    CHECK(nc_pick(t, 4, &s_ck, now, -80, retry, fresh) == 1);     /* nothing else due: this one after all */
    memset(&s_ck, 0, sizeof s_ck);
    CHECK(!nc_name_known(&s_ck, &m2, now));
}

/* The one a person pressed: found whatever its signal and its last check, while it is heard. */
static void test_one(void)
{
    nc_seen_t t[3];
    memset(t, 0, sizeof t);
    nc_bss_t a = mk(1), h = mk(2, -1, true, true), c = mk(3, -1, false), n = mk(4);
    nc_seen_put(t, 3, &a, -94, 6, 5000);
    nc_seen_put(t, 3, &h, -40, 6, 5000);          /* no name to join by */
    nc_seen_put(t, 3, &c, -40, 6, 5000);          /* not open */
    CHECK(nc_one(t, 3, a.bssid, 5000 + 15000, 15000) == 0);
    CHECK(nc_one(t, 3, a.bssid, 5000 + 15001, 15000) == -1);
    CHECK(nc_one(t, 3, h.bssid, 5000, 15000) == -1 && nc_one(t, 3, c.bssid, 5000, 15000) == -1);
    CHECK(nc_one(t, 3, n.bssid, 5000, 15000) == -1 && nc_one(t, 0, a.bssid, 5000, 15000) == -1);
}

/* One heard again since a moment: what a check waits for before it sends anything. */
static void test_heard_since(void)
{
    nc_seen_t t[3];
    memset(t, 0, sizeof t);
    nc_bss_t a = mk(1), b = mk(2), n = mk(4);
    nc_seen_put(t, 3, &a, -70, 6, 5000);
    nc_seen_put(t, 3, &b, -60, 6, 7000);
    CHECK(nc_heard_since(t, 3, a.bssid, 5000) == 0 && nc_heard_since(t, 3, a.bssid, 5001) == -1);
    CHECK(nc_heard_since(t, 3, b.bssid, 5001) == 1 && nc_heard_since(t, 3, n.bssid, 1) == -1 && nc_heard_since(t, 0, a.bssid, 1) == -1);
    nc_seen_put(t, 3, &a, -71, 6, 8000);
    CHECK(nc_heard_since(t, 3, a.bssid, 7500) == 0);
    nc_seen_put(t, 3, &a, -71, 6, 0x10);          /* across millis() wrapping */
    nc_seen_put(t, 3, &b, -60, 6, 0xffff0000u);
    CHECK(nc_heard_since(t, 3, a.bssid, 0xfffffff0u) == 0 && nc_heard_since(t, 3, b.bssid, 0x20) == -1);
}

/* How long a check may take: all its steps need while we stand or walk, on the move some 60 m of the way. */
static void test_limits(void)
{
    nc_limits_t l, f;
    nc_limits(0, 1, 0, &f);                       /* standing beside a wardrive: the full kind */
    CHECK(!f.whole && f.tries == NC_JOIN_TRIES && f.join == NC_JOIN_MS && f.addr == 9000 && f.web == 16000 && !f.cut[0] && f.fresh == 6000);
    for (unsigned v : { 0u, 1u, 2u, NC_SPEED_NONE })
        for (int side : { 0, 1 })
            for (int one : { 0, 1 }) {
                nc_limits(v, side, one, &l);
                if (v == NC_SPEED_NONE && side && !one) continue;
                CHECK(!memcmp(&l, &f, sizeof l));  /* ... on foot, or with no speed known and nothing beside it, or pressed: the same */
            }
    nc_limits(NC_SPEED_NONE, 1, 0, &l);           /* no speed, beside a wardrive: a display from before it says so too */
    CHECK(l.whole == NC_WHOLE_SIDE && !strcmp(l.cut, NC_WHY_LATE) && l.fresh == NC_FRESH_MS);
    uint32_t whole = ~0u, fresh = ~0u;
    for (unsigned v = NC_SPEED_FOOT + 1; v < NC_SPEED_NONE; ++v) {
        nc_limits_t s;
        nc_limits(v, 1, 0, &l);
        nc_limits(v, 0, 0, &s);
        CHECK(!memcmp(&l, &s, sizeof l));         /* on the move it is the road that counts, not what runs beside it */
        CHECK(l.whole >= NC_WHOLE_MIN && l.whole <= NC_WHOLE_MAX && l.whole <= whole && l.fresh <= fresh);
        CHECK(l.fresh >= NC_FRESH_MIN && l.fresh <= NC_FRESH_MS && !strcmp(l.cut, NC_WHY_PAST));
        if (l.whole < NC_WHOLE_MAX && l.whole > NC_WHOLE_MIN) CHECK(l.whole * v <= 60000u && l.whole * v > 60000u - v);
        CHECK(l.hear + l.join + 1500 <= l.whole);  /* the listen, a whole try, and still time for an address */
        whole = l.whole, fresh = l.fresh;
        nc_limits(v, 1, 1, &s);                   /* pressed: the longest there is on the move, three tries */
        CHECK(s.whole == NC_WHOLE_MAX && s.tries == NC_JOIN_TRIES && !strcmp(s.cut, NC_WHY_PAST));
    }
    nc_limits(14, 1, 0, &l);                      /* a street at 50 km/h */
    CHECK(l.whole == 4285 && l.join == 1300 && l.hear == 400 && l.web == 2000);
    CHECK(f.hear >= 5 * 103u && l.hear >= 3 * 103u);   /* beacons every 102.4 ms: one lost is not the end of it */
    /* the BLE scan still for a short try, whole, and for no longer: with the moment until its first report it stays
     * under 2 s */
    CHECK(l.join < NC_OFF_MS && NC_OFF_MS + 400u < 2000u);
    CHECK(strlen(NC_WHY_PAST) <= 20 && strlen(NC_WHY_LATE) <= 20);   /* NETRES "why" whole */
}

/* What each step has left, the whole check's end before its own but for the pages'. */
static void test_left(void)
{
    nc_limits_t f, l;
    nc_limits(0, 1, 0, &f);
    nc_limits(14, 1, 0, &l);                      /* 4285 ms in all */
    const uint32_t t = 0xfffffc00u;               /* (across millis() wrapping) */
    CHECK(nc_left(&f, NC_HEAR, t, t, t) == 600 && nc_left(&f, NC_HEAR, t, t, t + 600) == 0 && nc_left(&f, NC_HEAR, t, t, t + 90000) == 0);
    CHECK(nc_left(&f, NC_JOIN, t, t + 7000, t + 7100) == 2600);
    CHECK(nc_left(&f, NC_ADDR, t, t + 9000, t + 17999) == 1 && nc_left(&f, NC_ADDR, t, t + 9000, t + 18000) == 0);
    CHECK(nc_left(&f, NC_WEB, t, t + 18000, t + 18000) == 16000);
    CHECK(nc_left(&l, NC_HEAR, t, t, t + 399) == 1 && nc_left(&l, NC_JOIN, t, t + 100, t + 1400) == 0);
    CHECK(nc_left(&l, NC_ADDR, t, t + 500, t + 500) == 3785 && nc_left(&l, NC_ADDR, t, t + 500, t + 4285) == 0);
    CHECK(nc_left(&l, NC_WEB, t, t + 1500, t + 1500) == 2785);   /* an address early on: what is left of it all */
    CHECK(nc_left(&l, NC_WEB, t, t + 4200, t + 4200) == 2000 && nc_left(&l, NC_WEB, t, t + 4200, t + 6200) == 0);   /* late: 2 s */
    /* begun at a red light, ten seconds into a slow address; the car drives off: over at once */
    CHECK(nc_left(&f, NC_ADDR, t, t + 4000, t + 10000) == 3000 && nc_left(&l, NC_ADDR, t, t + 4000, t + 10000) == 0);
    /* ... with the pages under way they get their 2 s, no more; and begun on the move, all there is once the car stands */
    CHECK(nc_left(&l, NC_WEB, t, t + 9500, t + 10000) == 1500 && nc_left(&l, NC_WEB, t, t + 4000, t + 10000) == 0);
    CHECK(nc_left(&f, NC_ADDR, t, t + 500, t + 4000) == 5500);
    for (unsigned v : { 0u, 3u, 8u, 14u, 30u, 90u, NC_SPEED_NONE })
        for (int one : { 0, 1 }) {
            nc_limits(v, 1, one, &l);
            uint32_t all = 0;                     /* the longest a check can go on: every step to its end */
            for (int step : { NC_HEAR, NC_JOIN, NC_ADDR, NC_WEB }) {
                const uint32_t at = all;
                while (nc_left(&l, step, 0, at, all)) ++all;
            }
            CHECK(l.whole ? all <= l.whole + 2000 : all == 600 + NC_JOIN_MS + 9000 + 16000);
        }
}

/* One cut short: again after a minute, then two, four and five while that goes on; from the start again once it
 * came to a result. */
static void test_past(void)
{
    memset(&s_ck, 0, sizeof s_ck);
    nc_bss_t a = mk(1), b = mk(1);
    memcpy(a.ssid, "Mall", 4), a.ssid_len = 4;
    b.bssid[0] ^= 0x40;
    memcpy(b.ssid, "Mall", 4), b.ssid_len = 4;
    const uint32_t retry = 30 * 60000u;
    uint32_t t = 0xfff00000u;
    for (uint32_t w : { 60000u, 120000u, 240000u, 300000u, 300000u, 300000u }) {
        nc_ck_past(&s_ck, &a, t);
        CHECK(!nc_ck_due(&s_ck, a.bssid, t + w - 1, retry) && nc_ck_due(&s_ck, a.bssid, t + w, retry));
        CHECK(!nc_name_known(&s_ck, &b, t + 1));  /* nothing is known of its name by that */
        t += w;
    }
    nc_ck_past(&s_ck, &a, t);
    CHECK(nc_ck_due(&s_ck, a.bssid, t + 30000, 30000));   /* a shorter wait still holds */
    nc_ck_put(&s_ck, &a, t, NC_INET);
    CHECK(!nc_ck_due(&s_ck, a.bssid, t + retry - 1, retry));
    nc_ck_past(&s_ck, &a, t);
    CHECK(nc_ck_due(&s_ck, a.bssid, t + 60000, retry) && !nc_ck_due(&s_ck, a.bssid, t + 59999, retry));
    nc_ck_forget(&s_ck, a.bssid);
    CHECK(nc_ck_due(&s_ck, a.bssid, t, retry));
    for (int res = NC_NONE; res < NC_RES_N; ++res)
        for (const char *w : { NC_WHY_PAST, NC_WHY_LATE, "", "not heard any more", "drove past", "drove past it " })
            CHECK((nc_cut(res, w) != 0) == (res == NC_NOJOIN && (w == std::string(NC_WHY_PAST) || w == std::string(NC_WHY_LATE))));
    CHECK(!nc_cut(NC_NOJOIN, nullptr));
}

/* A try to join that came to nothing: again after a lost frame or a busy access point's no, never after one
 * that says what it would only say again, three tries and nine seconds at most; on the move one more at most, and
 * only after one that failed at once. */
static void test_join_again(void)
{
    nc_limits_t f, m, o;
    nc_limits(0, 0, 0, &f);
    nc_limits(14, 1, 0, &m);
    nc_limits(14, 1, 1, &o);
    for (unsigned r : { 0u, 2u, 4u, 8u, 15u, 34u, 200u, 201u, 202u, 203u, 204u, 205u, 212u }) {
        CHECK(nc_join_again(&f, r, 1, 4000) && nc_join_again(&f, r, 2, 8000) && !nc_join_no(r));
        CHECK(!nc_join_again(&f, r, NC_JOIN_TRIES, 100) && !nc_join_again(&f, r, 1, NC_JOIN_ALL_MS));
        CHECK(nc_join_again(&m, r, 1, 300) && !nc_join_again(&m, r, 1, 1300) && !nc_join_again(&m, r, 2, 600));
        CHECK(nc_join_again(&o, r, 2, 2900) && !nc_join_again(&o, r, 3, 2900) && !nc_join_again(&o, r, 1, 3000));
    }
    for (unsigned r : { 5u, 10u, 11u, 210u, 211u })
        for (const nc_limits_t *l : { &f, &m, &o }) CHECK(nc_join_no(r) && !nc_join_again(l, r, 1, 100));
    CHECK(NC_JOIN_TRIES * NC_JOIN_MS + (NC_JOIN_TRIES - 1) * 400u <= NC_JOIN_ALL_MS);   /* every try whole, the moments between too */
    CHECK(NC_JOIN_MS >= NC_JOIN_LOOK + 2000u);   /* the look, and the driver's second for each of the two answers */
    CHECK(NC_JOIN_LOOK >= 4 * 103u && NC_JOIN_LOOK <= 1500u);   /* four beacons at least; the driver takes no more */
}

/* The name a join gives the network: a plausible host name whatever the dice say, of every kind, hardly ever
 * the same twice, and never a word of ours. */
static void test_join_name(void)
{
    uint32_t x = 0x1234567;
    std::vector<std::string> all;
    int kinds[4] = { 0 };
    bool well = true, ours = false;
    size_t longest = 0;
    for (int i = 0; i < 20000; ++i) {
        uint8_t r[18];
        for (uint8_t &b : r) {
            x ^= x << 13, x ^= x >> 17, x ^= x << 5;
            b = (uint8_t)(x >> 11);
        }
        char n[NC_NAME_CAP + 1];
        memset(n, '#', sizeof n);
        const int len = nc_join_name(r, n);
        well = well && len == (int)strlen(n) && len >= 4 && len < NC_NAME_CAP && n[NC_NAME_CAP] == '#' && n[0] != '-' && n[len - 1] != '-';
        for (int k = 0; k < len; ++k) well = well && (isalnum((unsigned char)n[k]) || n[k] == '-');
        std::string low(n);
        for (char &c : low) c = (char)tolower((unsigned char)c);
        for (const char *w : { "esp32", "espressif", "recon", "oui", "freedriver" }) {
            const size_t at = low.find(w);   /* (a random tail may spell "oui": the head never does) */
            ours = ours || (at != std::string::npos && at < 8 && low.compare(0, 8, "desktop-") && low.compare(0, 7, "laptop-") && low.compare(0, 8, "android-"));
        }
        ++kinds[!strncmp(n, "DESKTOP-", 8) ? 0 : !strncmp(n, "LAPTOP-", 7) ? 1 : !strncmp(n, "android-", 8) ? 2 : 3];
        longest = std::max(longest, strlen(n));
        if (strchr(n, '-') && strncmp(n, "Pixel", 5) && strncmp(n, "Galaxy", 6)) all.push_back(n);
    }
    CHECK(well && !ours && longest == 24);
    for (int k : kinds) CHECK(k > 4000);
    std::sort(all.begin(), all.end());
    CHECK(std::unique(all.begin(), all.end()) == all.end());   /* the ones with a random tail: 15,000, no two alike */
    uint8_t lo[18] = { 0 }, hi[18];
    memset(hi, 0xff, sizeof hi);
    char a[NC_NAME_CAP], b[NC_NAME_CAP];
    CHECK(nc_join_name(lo, a) == 15 && !strcmp(a, "DESKTOP-0000000"));
    CHECK(nc_join_name(hi, b) > 0 && strcmp(a, b));
}

/* The scan's turn after a check: as long as the check, 4 s at least; beside a wardrive three times as long,
 * 8 s at least, so the checks never take more than a quarter of the time; after a moment alone 1 and 2 s. */
static void test_gap(void)
{
    CHECK(nc_gap(0, 0) == 1000 && nc_gap(1000, 0) == 1000 && nc_gap(1001, 0) == 4000 && nc_gap(2400, 0) == 4000 && nc_gap(9000, 0) == 9000);
    CHECK(nc_gap(0, 1) == 2000 && nc_gap(450, 1) == 2000 && nc_gap(1000, 1) == 3000 && nc_gap(1001, 1) == 8000);
    CHECK(nc_gap(2400, 1) == 8000 && nc_gap(4000, 1) == 12000);
    for (uint32_t took = 100; took <= 40000; took += 100) {
        CHECK(took * 2 <= took + nc_gap(took, 0));
        CHECK(took * 4 <= took + nc_gap(took, 1));
    }
}

/* What a check that did not get onto the network leaves as it was. */
static void test_tells_less(void)
{
    for (int res = NC_NONE; res < NC_RES_N; ++res)
        for (int was = NC_NONE; was < NC_RES_N; ++was) {
            const bool off = res == NC_NOJOIN || res == NC_NODHCP, knew = was == NC_INET || was == NC_PORTAL || was == NC_NOUPLINK;
            CHECK((nc_tells_less(res, was) != 0) == (off && knew));
        }
}

static void test_hex(void)
{
    char h[65];
    const uint8_t s[] = { 'C', 'a', 0xc3, 0xa9, 0x00, '"', '\\' };
    nc_hex(h, s, sizeof s);
    CHECK(!strcmp(h, "4361c3a900225c"));
    uint8_t back[32];
    CHECK(nc_unhex(h, back, sizeof back) == (int)sizeof s && !memcmp(back, s, sizeof s));
    CHECK(nc_unhex("ABcd", back, 32) == 2 && back[0] == 0xab && back[1] == 0xcd);
    CHECK(nc_unhex("abc", back, 32) == -1);
    CHECK(nc_unhex("zz", back, 32) == -1);
    CHECK(nc_unhex("aabbcc", back, 2) == -1);
    CHECK(nc_unhex("", back, 32) == 0);
    nc_hex(h, s, 0);
    CHECK(h[0] == 0);
}

/* ---------------------------------------------------------------- DNS */
static std::vector<uint8_t> name_bytes(const char *n)
{
    std::vector<uint8_t> v;
    while (*n) {
        const char *d = strchr(n, '.');
        size_t l = d ? (size_t)(d - n) : strlen(n);
        v.push_back((uint8_t)l);
        v.insert(v.end(), n, n + l);
        n += l;
        if (*n == '.') ++n;
    }
    v.push_back(0);
    return v;
}

static void test_dns(void)
{
    uint8_t q[128];
    int n = nc_dns_query(q, sizeof q, 0xbeef, "connectivitycheck.gstatic.com");
    CHECK(n == 12 + 31 + 4);
    CHECK(q[0] == 0xbe && q[1] == 0xef && q[2] == 0x01 && q[5] == 1 && q[7] == 0);
    CHECK(q[12] == 17 && !memcmp(q + 13, "connectivitycheck", 17) && q[30] == 7 && q[38] == 3 && q[42] == 0);
    CHECK(q[n - 3] == 1 && q[n - 1] == 1);
    CHECK(nc_dns_query(q, 20, 1, "connectivitycheck.gstatic.com") == 0);    /* will not fit */
    CHECK(nc_dns_query(q, sizeof q, 1, "a..b") == 0);                      /* an empty label */
    std::string l64(64, 'a');
    CHECK(nc_dns_query(q, sizeof q, 1, l64.c_str()) == 0);                 /* a label over 63 */

    /* an answer: the question, a CNAME, two A records, names compressed */
    std::vector<uint8_t> r = { 0xbe, 0xef, 0x81, 0x80, 0, 1, 0, 3, 0, 0, 0, 0 };
    auto qn = name_bytes("captive.apple.com");
    r.insert(r.end(), qn.begin(), qn.end());
    r.insert(r.end(), { 0, 1, 0, 1 });
    r.insert(r.end(), { 0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 6, 3, 'c', 'd', 'n', 0xc0, 20 });   /* CNAME */
    r.insert(r.end(), { 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 17, 253, 1, 2 });
    r.insert(r.end(), { 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 17, 253, 1, 3 });
    uint32_t ip[4];
    int rc;
    CHECK(nc_dns_answer(r.data(), (int)r.size(), 0xbeef, ip, 4, &rc) == 2 && rc == 0);
    CHECK(ip[0] == (17u << 24 | 253u << 16 | 1u << 8 | 2u) && ip[1] == (17u << 24 | 253u << 16 | 1u << 8 | 3u));
    CHECK(nc_dns_answer(r.data(), (int)r.size(), 0xbeef, ip, 1, &rc) == 1);
    CHECK(nc_dns_answer(r.data(), (int)r.size(), 0xbeee, ip, 4, &rc) == 0 && rc == -1);   /* not ours */
    CHECK(nc_dns_answer(r.data(), (int)r.size() - 3, 0xbeef, ip, 4, &rc) == 1);           /* cut short */
    CHECK(nc_dns_answer(r.data(), 20, 0xbeef, ip, 4, &rc) == 0);
    std::vector<uint8_t> asks = r;
    asks[2] = 0x01;                               /* a question, not an answer */
    CHECK(nc_dns_answer(asks.data(), (int)asks.size(), 0xbeef, ip, 4, &rc) == 0 && rc == -1);
    /* no such name */
    std::vector<uint8_t> nx = { 0x12, 0x34, 0x81, 0x83, 0, 1, 0, 0, 0, 0, 0, 0 };
    nx.insert(nx.end(), qn.begin(), qn.end());
    nx.insert(nx.end(), { 0, 1, 0, 1 });
    CHECK(nc_dns_answer(nx.data(), (int)nx.size(), 0x1234, ip, 4, &rc) == 0 && rc == 3);
    /* a pointer to itself: no endless walk */
    std::vector<uint8_t> loop = { 0x12, 0x34, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0, 0xc0, 12, 0, 1, 0, 1,
                                  0xc0, 18, 0, 1, 0, 1, 0, 0, 0, 1, 0, 4, 1, 2, 3, 4 };
    CHECK(nc_dns_answer(loop.data(), (int)loop.size(), 0x1234, ip, 4, &rc) == 1);
    std::vector<uint8_t> bad = { 0x12, 0x34, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0, 0x80, 1, 1 };   /* a reserved label type */
    CHECK(nc_dns_answer(bad.data(), (int)bad.size(), 0x1234, ip, 4, &rc) == 0);
    /* a long chain of labels that never ends inside the packet */
    std::vector<uint8_t> chain = { 0x12, 0x34, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0 };
    for (int i = 0; i < 200; ++i) chain.insert(chain.end(), { 1, 'a' });
    CHECK(nc_dns_answer(chain.data(), (int)chain.size(), 0x1234, ip, 4, &rc) == 0);

    CHECK(nc_ip_local(10u << 24 | 1));
    CHECK(nc_ip_local(172u << 24 | 16u << 16 | 1));
    CHECK(nc_ip_local(172u << 24 | 31u << 16 | 1));
    CHECK(!nc_ip_local(172u << 24 | 32u << 16 | 1));
    CHECK(nc_ip_local(192u << 24 | 168u << 16 | 4));
    CHECK(nc_ip_local(169u << 24 | 254u << 16 | 4));
    CHECK(nc_ip_local(127u << 24 | 1));
    CHECK(nc_ip_local(100u << 24 | 64u << 16 | 1));
    CHECK(!nc_ip_local(100u << 24 | 128u << 16 | 1));
    CHECK(!nc_ip_local(142u << 24 | 250u << 16 | 1));
    CHECK(!nc_ip_local(8u << 24 | 8u << 16 | 8u << 8 | 8u));
}

/* --------------------------------------------------------------- HTTP */
static int verdict(int probe, const char *ans, int closed)
{
    nc_http_t h;
    nc_http_parse(ans, (int)strlen(ans), &h);
    const char *body = h.hdr_end ? ans + h.hdr_end : "";
    return nc_probe_verdict(probe, &h, body, (int)strlen(body), closed);
}

static void test_http(void)
{
    nc_http_t h;
    const char *a = "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\nDate: x\r\n\r\n";
    nc_http_parse(a, (int)strlen(a), &h);
    CHECK(h.code == 204 && h.clen == 0 && h.hdr_end == (int)strlen(a) && !h.loc[0]);
    const char *r = "HTTP/1.1 302 Found\r\nlocation:   http://Portal.Example.net:8080/login?u=http://x/\r\ncontent-length: 5\r\n\r\nhello";
    nc_http_parse(r, (int)strlen(r), &h);
    CHECK(h.code == 302 && h.clen == 5 && !strcmp(h.loc, "http://Portal.Example.net:8080/login?u=http://x/"));
    char host[64];
    CHECK(nc_url_host(h.loc, host, sizeof host) && !strcmp(host, "portal.example.net"));
    const char *lf = "HTTP/1.0 200 OK\nContent-Type: text/html\n\n<html>";
    nc_http_parse(lf, (int)strlen(lf), &h);
    CHECK(h.code == 200 && h.clen == -1 && h.hdr_end == (int)strlen(lf) - 6);
    const char *part = "HTTP/1.1 200 OK\r\nContent-Le";
    nc_http_parse(part, (int)strlen(part), &h);
    CHECK(h.code == 200 && h.hdr_end == 0);
    nc_http_parse("HTTP/1.1 2", 10, &h);
    CHECK(h.code == 0);
    nc_http_parse("SSH-2.0-OpenSSH_9\r\n", 19, &h);
    CHECK(h.code == 0);
    nc_http_parse("HTTP/1.1 abc OK\r\n\r\n", 19, &h);
    CHECK(h.code == 0);
    std::string longloc = "HTTP/1.1 301 Moved\r\nLocation: http://a.example/" + std::string(300, 'p') + "\r\n\r\n";
    nc_http_parse(longloc.data(), (int)longloc.size(), &h);
    CHECK(h.code == 301 && strlen(h.loc) == sizeof h.loc - 1 && h.hdr_end == (int)longloc.size());
    CHECK(nc_url_host(h.loc, host, sizeof host) && !strcmp(host, "a.example"));

    CHECK(nc_url_host("https://user:pw@Login.Hotspot.io/x", host, sizeof host) && !strcmp(host, "login.hotspot.io"));
    CHECK(nc_url_host("//cdn.portal.org/a", host, sizeof host) && !strcmp(host, "cdn.portal.org"));
    CHECK(nc_url_host("'http://10.0.0.1/login'", host, sizeof host) && !strcmp(host, "10.0.0.1"));
    CHECK(!nc_url_host("/login.html", host, sizeof host) && !host[0]);
    CHECK(!nc_url_host("login.html", host, sizeof host));
    CHECK(!nc_url_host("javascript:void(0)://x", host, sizeof host));
    CHECK(!nc_url_host("ht-tp://x.example/", host, sizeof host));
    char small[8];
    CHECK(nc_url_host("http://abcdefghijklmnop.example/", small, sizeof small) == 7 && !strcmp(small, "abcdefg"));

    CHECK(nc_body_host("<html><head><meta http-equiv=\"refresh\" content=\"0; URL=http://wifi.example.com/landing\">", host,
                       sizeof host) &&
          !strcmp(host, "wifi.example.com"));
    CHECK(nc_body_host("<script>window.location.href = \"https://splash.example/?x\";</script>", host, sizeof host) &&
          !strcmp(host, "splash.example"));
    CHECK(nc_body_host("<script>location.replace('http://gw.local.lan/')</script>", host, sizeof host) &&
          !strcmp(host, "gw.local.lan"));
    CHECK(nc_body_host("<script>var location2; location = 'http://p.example/'</script>", host, sizeof host) &&
          !strcmp(host, "p.example"));
    CHECK(nc_body_host("<form method=post action=\"http://auth.example/accept\">", host, sizeof host) &&
          !strcmp(host, "auth.example"));
    CHECK(!nc_body_host("<html><body>Welcome. Location: lobby.</body></html>", host, sizeof host) && !host[0]);
    CHECK(!nc_body_host("", host, sizeof host));

    /* example.com: an ordinary page nobody lets through before a sign-in */
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 200 OK\r\n\r\n<html><title>Example Domain</title>", 0) == NC_INET);   /* (not all in yet) */
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3a2\r\n<!doctype html><title>Example Domain</title>", 0) == NC_INET);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 200 OK\r\n\r\n<html>Welcome, please sign in</html>", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 200 OK\r\n\r\n<html>", 0) == NC_NONE);                  /* cut off by a slow network: no word */
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n<html>", 0) == NC_PORTAL);   /* all there is */
    CHECK(verdict(NC_PROBE_E, ("HTTP/1.1 200 OK\r\n\r\n" + std::string(512, 'x')).c_str(), 0) == NC_PORTAL);   /* enough to tell */
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 302 Found\r\nLocation: http://login.hotel.example/\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 302 Found\r\nLocation: /login\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 301 Moved\r\nLocation: https://example.com/\r\n\r\n", 1) == NC_NONE);      /* its own: the next page tells */
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 301 Moved\r\nLocation: https://www.example.com/\r\n\r\n", 1) == NC_NONE);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 302 Found\r\nLocation: http://example.com.portal.example/\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 404 Not Found\r\n\r\n", 1) == NC_NONE);
    CHECK(verdict(NC_PROBE_E, "HTTP/1.1 503 Busy\r\n\r\n", 1) == NC_NONE && verdict(NC_PROBE_E, "garbage", 1) == NC_NONE);
    for (int p : { NC_PROBE_E, NC_PROBE_G, NC_PROBE_A })
        CHECK(verdict(p, "HTTP/1.1 511 Network Authentication Required\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_A, "HTTP/1.1 200 OK\r\n\r\n<HTML><HEAD>", 0) == NC_NONE);              /* Apple's, cut off */
    /* gstatic */
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 204 No Content\r\n\r\n", 1) == NC_INET);
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n", 0) == NC_INET);
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 200 OK\r\n\r\n", 1) == NC_INET);       /* closed, nothing in it */
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 200 OK\r\n\r\n", 0) == NC_PORTAL);     /* a page that never came */
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 200 OK\r\n\r\n<html>login</html>", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 302 Found\r\nLocation: http://p/\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 307 Temporary\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 403 Forbidden\r\n\r\n", 1) == NC_NONE);
    CHECK(verdict(NC_PROBE_G, "HTTP/1.1 503 Busy\r\n\r\n", 1) == NC_NONE);
    CHECK(verdict(NC_PROBE_G, "garbage", 1) == NC_NONE);
    /* Apple */
    CHECK(verdict(NC_PROBE_A,
                  "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 68\r\n\r\n"
                  "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>",
                  1) == NC_INET);
    CHECK(verdict(NC_PROBE_A, "HTTP/1.1 200 OK\r\n\r\n<html>Please log in</html>", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_A, "HTTP/1.1 302 Found\r\nLocation: https://x.example/\r\n\r\n", 1) == NC_PORTAL);
    CHECK(verdict(NC_PROBE_A, "HTTP/1.1 404 Not Found\r\n\r\n", 1) == NC_NONE);
    CHECK(verdict(NC_PROBE_A, "HTTP/1.1 204 No Content\r\n\r\n", 1) == NC_PORTAL);   /* not Apple's page */
}

/* Every way the three pages can answer (INTERNET, a portal, nothing): which is asked for, in what order, and
 * what they come to. The ordinary page settles it whenever it says anything; gstatic's 204 alone never is
 * the internet (some portals let it through); a portal told by any page that was asked is a portal. */
static void test_chain(void)
{
    const int8_t say[3] = { NC_INET, NC_PORTAL, NC_NONE };
    for (int8_t e : say)
        for (int8_t g : say)
            for (int8_t a : say) {
                const int8_t would[NC_PROBES] = { e, g, a };
                int8_t got[NC_PROBES] = { -1, -1, -1 };
                std::string order;
                for (int k; (k = nc_probe_next(got)) >= 0;) {
                    CHECK(k < NC_PROBES && got[k] < 0 && order.size() < 3);
                    if (k >= NC_PROBES || got[k] >= 0) break;
                    got[k] = would[k];
                    order += "EGA"[k];
                }
                const int v = nc_probes_say(got);
                if (e != NC_NONE) CHECK(order == "E" && v == e);
                else if (g != NC_INET) CHECK(order == "EG" && v == g);
                else CHECK(order == "EGA" && v == a);
            }
    const int8_t cut[NC_PROBES] = { -1, -1, -1 }, cut2[NC_PROBES] = { NC_NONE, NC_INET, -1 };
    CHECK(nc_probes_say(cut) == NC_NONE && nc_probes_say(cut2) == NC_NONE);   /* out of time part way: no word of the internet */
}

/* -------------------------------------------------------------- lines */
static void test_lines(void)
{
    nc_seen_t s;
    memset(&s, 0, sizeof s);
    s.b = mk(7, 0x13);
    s.b.ch = 0;
    s.rxch = 149;
    s.rssi = -61;
    char line[256];
    int n = nc_seen_line(line, sizeof line, &s);
    CHECK(n > 0 && !strcmp(line, "{\"b\":\"020000000007\",\"s\":\"6e657437\",\"ch\":149,\"r\":-61,\"iw\":19}"));
    printf("LINE %s\n", line);
    n = nc_res_line(line, sizeof line, &s, NC_PORTAL, "login.example", 2345, "", 0, 1);
    CHECK(n > 0 && strstr(line, "\"res\":\"portal\",\"h\":\"login.example\",\"ms\":2345,\"why\":\"\",\"dh\":0,\"t\":1}"));
    printf("LINE %s\n", line);
    n = nc_st_line(line, sizeof line, "join", &s, 12, 5, 3, "", 2);
    CHECK(n > 0 && !strcmp(line, "{\"st\":\"join\",\"b\":\"020000000007\",\"s\":\"6e657437\",\"n\":12,\"open\":5,\"q\":3,"
                                 "\"e\":\"\",\"t\":2}"));
    printf("LINE %s\n", line);
    n = nc_st_line(line, sizeof line, "fault", nullptr, 12, 5, 3, "radio: 3007", 0);
    CHECK(n > 0 && strstr(line, "\"st\":\"fault\",\"b\":\"\",\"s\":\"\",") && strstr(line, "\"e\":\"radio: 3007\",\"t\":0}"));
    printf("LINE %s\n", line);
    /* at their longest: a 32-byte name, a 64-character host, a 20-character reason, a 5-digit time */
    memset(s.b.ssid, 0xff, 32);
    s.b.ssid_len = 32;
    s.rssi = -128;
    s.b.iw = 255;
    s.rxch = 177;
    std::string host(70, 'h'), why(50, 'w');
    n = nc_res_line(line, 256, &s, NC_NOUPLINK, "", 4294967295u, why.c_str(), 1, 3);
    CHECK(n > 0 && n <= 255 && strstr(line, "\"ms\":99999,") && strstr(line, ("\"why\":\"" + why.substr(0, 20) + "\"").c_str()));
    n = nc_res_line(line, 256, &s, NC_PORTAL, host.c_str(), 4294967295u, why.c_str(), 1, 99);   /* a host: its why left out */
    CHECK(n > 0 && n <= 255 && strstr(line, "\"why\":\"\",\"dh\":1,\"t\":9}"));
    CHECK(strstr(line, ("\"h\":\"" + host.substr(0, 64) + "\"").c_str()) != nullptr);
    printf("LINE %s\n", line);
    printf("longest NETRES %d bytes\n", n);
    n = nc_st_line(line, 256, "listen", &s, 4294967295u, 64, 64, std::string(40, 'e').c_str(), 3);
    CHECK(n > 0 && n <= 255 && strstr(line, ("\"e\":\"" + std::string(23, 'e') + "\"").c_str()));
    printf("LINE %s\n", line);
    printf("longest NETST %d bytes\n", n);
    CHECK(nc_st_line(line, 60, "join", &s, 1, 1, 1, "", 1) == 0);              /* too small: nothing */
    n = nc_seen_line(line, 256, &s);
    CHECK(n > 0 && n <= 255);
    CHECK(nc_res_line(line, 40, &s, NC_INET, "", 1, "", 0, 1) == 0);           /* too small: nothing */
    CHECK(!strcmp(nc_res_name(NC_NODHCP), "nodhcp") && nc_res_from("nodhcp") == NC_NODHCP);
    CHECK(nc_res_from("x") == NC_NONE && nc_res_from(nullptr) == NC_NONE && !nc_res_name(99)[0]);
    for (int r = 1; r < NC_RES_N; ++r) CHECK(nc_res_from(nc_res_name(r)) == r);
    CHECK(!strcmp(nc_ant_name(3), "free public") && !strcmp(nc_ant_name(0x13), "free public"));
    /* why a join failed, in words: whole on the link (20 characters) whatever the driver's reason */
    char jw[24];
    size_t most = 0;
    for (unsigned r = 0; r < 256; ++r) {
        nc_join_why(r, jw, sizeof jw);
        if (strlen(jw) > most) most = strlen(jw);
    }
    CHECK(most > 0 && most <= 20);
    nc_join_why(201, jw, sizeof jw);
    CHECK(!strcmp(jw, "not heard any more"));                                  /* driven past it */
    nc_join_why(5, jw, sizeof jw);
    CHECK(!strcmp(jw, "it is full"));
    nc_join_why(2, jw, sizeof jw);
    CHECK(!strcmp(jw, "did not answer (2)"));
    nc_join_why(0, jw, sizeof jw);                                             /* no word from the driver: still looking for it */
    CHECK(!strcmp(jw, "not heard any more"));
    nc_join_why(203, jw, sizeof jw);
    CHECK(!strcmp(jw, "join refused (203)"));
    nc_join_why(210, jw, sizeof jw);
    CHECK(!strcmp(jw, "not open any more"));
}

/* -------------------------------------------------------------- order */
static void test_order(void)
{
    CHECK(nc_group(NC_INET, -1) == 0 && nc_group(NC_PORTAL, -1) == 1 && nc_group(NC_NOUPLINK, -1) == 2);
    CHECK(nc_group(NC_NODHCP, -1) == 3 && nc_group(NC_NOJOIN, -1) == 4 && nc_group(NC_NONE, -1) == 5);
    CHECK(nc_group(NC_NONE, 0x33) == 1 && nc_group(NC_NONE, 0x03) == 5 && nc_group(NC_NONE, 0x13) == 5);
    CHECK(nc_group(NC_INET, 0x33) == 0);          /* a check outranks what the beacon says */
    struct R { const char *name; nc_rank_t k; };
    std::vector<R> v = {
        { "open-near", { 5, 1, -40, -1, 900 } },
        { "inet-far", { 0, 0, -90, 2500, 100 } },
        { "inet-loud", { 0, 1, -50, 10, 800 } },
        { "inet-soft", { 0, 1, -70, 5, 800 } },
        { "inet-near", { 0, 0, -90, 300, 50 } },
        { "inet-nowhere-new", { 0, 0, -90, -1, 700 } },
        { "inet-nowhere-old", { 0, 0, -90, -1, 600 } },
        { "portal", { 1, 1, -30, 1, 900 } },
        { "nojoin", { 4, 1, -20, 1, 900 } },
        { "nouplink", { 2, 0, -80, 50, 900 } },
    };
    std::sort(v.begin(), v.end(), [](const R &a, const R &b) { return nc_rank_cmp(&a.k, &b.k) < 0; });
    const char *want[] = { "inet-loud", "inet-soft", "inet-near", "inet-far", "inet-nowhere-new", "inet-nowhere-old",
                           "portal", "nouplink", "nojoin", "open-near" };
    for (size_t i = 0; i < v.size(); ++i) {
        CHECK(!strcmp(v[i].name, want[i]));
        if (strcmp(v[i].name, want[i])) printf("  at %zu: %s, wanted %s\n", i, v[i].name, want[i]);
    }
    nc_rank_t a = { 0, 0, 0, -1, 0xfffffff0u }, b = { 0, 0, 0, -1, 0x10u };   /* b newer, across the wrap */
    CHECK(nc_rank_cmp(&b, &a) < 0 && nc_rank_cmp(&a, &b) > 0 && nc_rank_cmp(&a, &a) == 0);
}

/* One network to a person: one name, and near each other. */
static void test_one_net(void)
{
    CHECK(nc_one_net("Mall", "Mall", 1, 1, 5000, 1, 2));                       /* both heard from here: one place */
    CHECK(!nc_one_net("Mall", "mall", 1, 1, -1, 1, 1) && !nc_one_net("", "", 1, 1, 0, 1, 1));
    CHECK(nc_one_net("Mall", "Mall", 1, 0, NC_NEAR_M, 1, 99999999) && !nc_one_net("Mall", "Mall", 1, 0, NC_NEAR_M + 1, 1, 1));
    CHECK(nc_one_net("Mall", "Mall", 0, 0, 10, 1, 99999999));                  /* a chain's shops apart, its aisles together */
    CHECK(nc_one_net("Mall", "Mall", 0, 0, -1, 1000, 1000 + NC_SAME_MS));      /* no places: by when */
    CHECK(!nc_one_net("Mall", "Mall", 0, 0, -1, 1000, 1001 + NC_SAME_MS) && !nc_one_net("Mall", "Mall", 1, 0, -1, 1001 + NC_SAME_MS, 1000));
    CHECK(nc_one_net("Mall", "Mall", 0, 0, -1, 0xffffff00u, 0x100u));          /* across millis() wrapping */
}

int main(void)
{
    test_bss();
    test_seen();
    test_checks();
    test_pick();
    test_same_name();
    test_one();
    test_heard_since();
    test_limits();
    test_left();
    test_past();
    test_join_again();
    test_join_name();
    test_gap();
    test_tells_less();
    test_hex();
    test_dns();
    test_http();
    test_chain();
    test_lines();
    test_order();
    test_one_net();
    if (fails) printf("%d of %d checks failed\n", fails, checks);
    else printf("%d checks: beacons, tables, picks, joins, DNS, HTTP, verdicts, lines, order\n", checks);
    return fails ? 1 : 0;
}
