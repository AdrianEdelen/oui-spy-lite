// FREEDRIVER on the display (the real lib/recon_shell/src/freedriver.cpp, a made-up clock and link): what it
// asks of the C5, and what it makes of the answers.
//   The check joins networks, so its flag must go out only after a person switched it on: never at a start,
// from the Recon's screen, from the app's page (`net look`), a list or a setting; and off must stop it at once.
// CHECK NOW (`net one`) asks for that one network, with a flag of its own, and is over with its result. A C5
// whose scanner is from before FREEDRIVER is asked nothing, its check never on, and the screen says so. Every ask
// says how fast we move, and beside a wardrive that the check is its guest; while a module has the C5 for itself
// none asks for a check, and the screen and the phone name that module.
//   The answers are lines the C5's own code makes (netcheck_core.h), each step and result said as it is: the
// network being tried by name, which try it is, the address, the page, what came of it; the access points of
// one name as one network, told of once; a later try that did not get on leaves what was found; one cut short on
// the move is no answer of the network's; the C5's own failures never told as the network's. Every line the phone
// gets is read back as JSON (run_tests.sh).
#include <Arduino.h>
#include <ArduinoJson.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <set>
#include <string>
#include <vector>

#include "link_proto.h"
#include "freedriver.h"
#include "netcheck_core.h"
#include "rb_gps.h"
#include "rb_wardrive.h"
#include "rb_out_redirect.h"

Heard g_said;
uint16_t ui_accent_px = 1, ui_title_px = 2;

static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
static bool g_fix;
static double g_lat = 10, g_lon = 20;
static float g_acc = 5;
bool gpsFixNow(double &la, double &lo, float &acc, GpsUse *)
{
    la = g_lat, lo = g_lon, acc = g_acc;
    return g_fix;
}

static bool g_motion, g_wd;
static float g_mps;
bool gpsMotion(float &mps, float &crs)
{
    if (g_motion) mps = g_mps, crs = -1;
    return g_motion;
}
bool wdOn() { return g_wd; }

struct Ask {
    uint32_t ms;
    uint8_t flags;
    uint8_t one[6];
    uint8_t speed;
};
static std::vector<Ask> g_asks;
void shell_link_send(uint8_t type, uint8_t a, uint8_t, const uint8_t *p, int len)
{
    if (type != LINK_T_SCAN || a != LINK_SCAN_NET || len < (int)sizeof(link_net_ask_t)) return;
    link_net_ask_t w;
    memcpy(&w, p, sizeof w);
    Ask k = { g_ms, w.flags, {}, w.speed };
    memcpy(k.one, w.one, 6);
    g_asks.push_back(k);
}

static int n_ok, n_bad;
static void check(bool ok, const char *what)
{
    ok ? ++n_ok : ++n_bad;
    if (!ok) printf("FAIL  %s (%d asks, %s)\n", what, (int)g_asks.size(), g_asks.empty() ? "-" : g_asks.back().flags & LINK_NET_F_CHECK ? "the check's flag in the last" : "no check in the last");
}

/* ms of the loop, a pass every 20 ms, the C5 in role, who having it for itself */
static void run(uint32_t ms, uint8_t role = LINK_ROLE_SURVEY, bool scanner = true, uint8_t who = FDW_NONE)
{
    for (uint32_t t = 0; t < ms; t += 20) {
        g_ms += 20;
        freedriver_tick(scanner, role, who);
    }
}
static void net(const char *rest) { freedriver_console("net", rest); }
static bool head(const char *w)                  /* what the screen's header says */
{
    uint16_t col;
    bool busy;
    return !strcmp(freedriver_state(&col, &busy), w);
}
static int joins(void)                           /* asks with the check's flag */
{
    int n = 0;
    for (const Ask &a : g_asks) n += !!(a.flags & LINK_NET_F_CHECK);
    return n;
}

static int ones(const uint8_t *b)                /* asks for that one alone */
{
    int n = 0;
    for (const Ask &a : g_asks) n += (a.flags & LINK_NET_F_ONE) && !memcmp(a.one, b, 6);
    return n;
}

/* ------------------------------------------------------------ the C5, in its own words */
static nc_seen_t ap(int i, const char *name, int rssi, int iw = -1, int ch = 6)
{
    nc_seen_t s;
    memset(&s, 0, sizeof s);
    s.b.bssid[0] = 0x02, s.b.bssid[4] = (uint8_t)(i >> 8), s.b.bssid[5] = (uint8_t)i;
    s.b.ssid_len = (uint8_t)strlen(name);
    memcpy(s.b.ssid, name, s.b.ssid_len);
    s.b.ch = (uint8_t)ch, s.b.iw = (int16_t)iw, s.b.open = 1;
    s.rssi = (int8_t)rssi;
    return s;
}
static void c5_seen(const nc_seen_t &s)
{
    char l[256];
    freedriver_line(LINK_LINE_NETSEEN, l, nc_seen_line(l, sizeof l, &s));
}
static void c5_res(const nc_seen_t &s, int res, const char *host = "", const char *why = "", int tries = 1, uint32_t ms = 2400)
{
    char l[256];
    freedriver_line(LINK_LINE_NETRES, l, nc_res_line(l, sizeof l, &s, res, host, ms, why, 0, tries));
}
static void c5_st(const char *st, const nc_seen_t *cur = nullptr, int tries = 0, const char *err = "", int open = 3)
{
    char l[256];
    freedriver_line(LINK_LINE_NETST, l, nc_st_line(l, sizeof l, st, cur, 7, open, 1, err, tries));
}
/* ms in that state, said every 2 s as the C5 does */
static void c5_in(uint32_t ms, const char *st, const nc_seen_t *cur = nullptr, int tries = 0, const char *err = "")
{
    for (uint32_t t = 0; t < ms; t += 2000) {
        c5_st(st, cur, tries, err);
        run(min<uint32_t>(2000, ms - t));
    }
}

/* ------------------------------------------------------------ what the phone is told */
static std::string g_all;
static void hush(void) { g_all += g_said.all, g_said.all.clear(); }
static bool last(const char *verb, JsonDocument &d)   /* the last such line since hush(), read */
{
    const std::string k = std::string(verb) + " {";
    const size_t a = ("\n" + g_said.all).rfind("\n" + k);
    if (a == std::string::npos) return false;
    const size_t b = g_said.all.find('\n', a);
    const std::string t = g_said.all.substr(a + k.size() - 1, b - a - k.size() + 1);
    return d.parse(t.data(), t.size());
}
static bool is(JsonDocument &d, const char *k, const char *v) { return !strcmp(d[k] | "?", v); }

/* ------------------------------------------------------------ what the screen is told */
static freedriver_live_t live(void)
{
    freedriver_live_t l;
    freedriver_live(&l);
    return l;
}
static bool at(int step, const char *name)       /* the live part: this step, of this network ("" none) */
{
    const freedriver_live_t l = live();
    return l.at == step && (l.r ? !strcmp(l.r->ssid, name) : !name[0]);
}
static int found(const char *name)               /* where that network is in the list, -1 not there */
{
    int n = -1;
    for (int i = 0; i < freedriver_count(); ++i)
        if (!strcmp(freedriver_net(i)->r->ssid, name)) n = n < 0 ? i : -2;   /* (-2: there twice) */
    return n;
}

static void fresh(void)                          /* a screen just opened on an empty list, CHECK off */
{
    g_fix = false;
    freedriver_set(false);
    freedriver_forget();
    freedriver_screen(true);
    c5_in(30000, "listen");
    g_asks.clear();
    hush();
}

/* ------------------------------------------------------------ one row a network */
static void test_rows(void)
{
    fresh();
    c5_seen(ap(1, "Harbor", -60));
    c5_seen(ap(2, "Harbor", -50, -1, 149));
    c5_seen(ap(3, "Harbor", -70));
    c5_seen(ap(4, "Library", -75, 0x33));        /* its beacon names a portal */
    run(2500);
    const int h = found("Harbor"), l = found("Library");
    check(freedriver_count() == 2 && l == 0 && h == 1, "three access points of one name are one network, the portal its beacon names before it");
    check(h >= 0 && freedriver_net(h)->n == 3 && freedriver_net(h)->heard && freedriver_net(h)->rssi == -50, "as loud as its loudest");
    JsonDocument d;
    check(last("NET", d) && is(d, "ssid", "Library") && is(d, "adv", "portal") && is(d, "res", ""), "the phone is told of the one its beacon tells of");
    check(g_said.all.find("Harbor") == std::string::npos, "and of no other before it is checked");
    /* one of them checked: it speaks for them */
    net("on");
    c5_in(600, "join", nullptr);
    const nc_seen_t a = ap(3, "Harbor", -70);
    c5_res(a, NC_INET);
    run(2500);
    const freedriver_net_t *w = found("Harbor") >= 0 ? freedriver_net(found("Harbor")) : nullptr;
    check(found("Harbor") == 0 && w && w->n == 3 && w->r->res == NC_INET && w->rssi == -50, "the one whose internet works speaks for its network, first in the list");
    int done, inet;
    freedriver_tally(&done, &inet);
    check(done == 1 && inet == 1, "counted once");
    /* a chain's two shops, 5 km apart: two networks */
    fresh();
    g_fix = true;
    c5_seen(ap(10, "Coffee", -60));
    run(60000);
    g_lat += 0.045;
    c5_seen(ap(11, "Coffee", -60));
    run(2500);
    check(freedriver_count() == 2 && found("Coffee") == -2, "one name in two places is two networks");
    bool here;
    const freedriver_row_t *far = freedriver_by(ap(10, "", 0).b.bssid), *near = freedriver_by(ap(11, "", 0).b.bssid);
    const float m = freedriver_dist(far, &here);
    check(m > 4900 && m < 5100 && !here, "the far one's distance");
    check(freedriver_dist(near, &here) < 1 && here, "the near one is here");
    g_lat += 0.0009;                              /* 100 m on */
    check(freedriver_dist(near, &here) > 90 && !here, "100 m off is not here");
    g_acc = 150;
    check(freedriver_dist(near, &here) > 90 && here, "unless the fix cannot tell");
    g_acc = 5;
    check(!freedriver_hear(far) && freedriver_hear(near) == near, "the far one is not checked through the near one");
}

/* ------------------------------------------------------------ a check, step by step */
static void test_steps(void)
{
    fresh();
    const nc_seen_t a = ap(1, "Harbor", -52), b = ap(2, "Harbor", -60), o = ap(3, "Other", -70);
    c5_seen(a), c5_seen(b), c5_seen(o);
    check(at(FDL_OFF, "") && head("CHECK OFF"), "CHECK off: so it says");
    net("on");
    run(40);
    check(at(FDL_LOOK, "") && head("LOOKING") && joins() >= 1, "switched on: looking");
    c5_st("join", &a, 1);
    run(300);
    check(at(FDL_JOIN, "Harbor") && live().tries == 1 && head("CONNECTING"), "connecting, to which");
    check(freedriver_checking_is(a.b.bssid) && !freedriver_checking_is(b.b.bssid), "that access point");
    check(freedriver_checking_net(freedriver_by(b.b.bssid)) && !freedriver_checking_net(freedriver_by(o.b.bssid)), "and its network's others, no other network");
    run(1000);
    JsonDocument d;
    check(last("NETST", d) && is(d, "st", "join") && is(d, "ssid", "Harbor") && is(d, "mac", "02:00:00:00:00:01") && (d["try"] | 0) == 1, "the phone too");
    c5_st("join", &a, 2);
    run(1000);
    check(at(FDL_JOIN, "Harbor") && live().tries == 2, "the second try");
    c5_st("dhcp", &a);
    run(1000);
    check(at(FDL_ADDR, "Harbor") && head("CONNECTED") && !live().tries, "connected, waiting for an address");
    c5_st("dns", &a);
    check(at(FDL_WEB, "Harbor") && head("TESTING"), "an address: is there internet");
    c5_in(3000, "http", &a);
    check(at(FDL_WEB, "Harbor"), "still");
    const uint32_t finds = freedriver_finds(nullptr);
    hush();
    c5_res(a, NC_INET, "", "", 2, 4321);
    check(at(FDL_DONE, "Harbor") && live().res == NC_INET, "its result at once");
    check(last("NET", d) && is(d, "ssid", "Harbor") && is(d, "res", "inet") && (d["ms"] | 0) == 4321 && (d["tries"] | 0) == 2 && (d["age"] | -1) == 0, "the phone has it at once");
    const freedriver_row_t *f;
    check(freedriver_finds(&f) == finds + 1 && f && !strcmp(f->ssid, "Harbor"), "a find");
    c5_in(8000, "idle");
    check(at(FDL_DONE, "Harbor") && head("LOOKING"), "kept up while nothing else begins");
    c5_in(6000, "idle");
    check(at(FDL_LOOK, ""), "then looking again");
    /* the next one's beginning takes its place at once, and each way a check can end is said as it is */
    const struct { int res; const char *host, *why; } ends[] = { { NC_PORTAL, "login.example", "" }, { NC_NOUPLINK, "", "DNS does not answer" },
                                                                 { NC_NODHCP, "", "gave no address" }, { NC_NOJOIN, "", "did not answer (2)" } };
    for (const auto &e : ends) {
        const nc_seen_t n = ap(20 + e.res, (std::string("End ") + nc_res_name(e.res)).c_str(), -60);
        c5_seen(n);
        c5_st("join", &n, 1);
        check(at(FDL_JOIN, (std::string("End ") + nc_res_name(e.res)).c_str()), "the next one's beginning");
        run(1500);
        c5_res(n, e.res, e.host, e.why);
        const freedriver_row_t *r = live().r;
        check(live().at == FDL_DONE && live().res == e.res && r && !strcmp(r->host, e.host) && !strcmp(r->why, e.why), nc_res_name(e.res));
    }
    check(freedriver_finds(nullptr) == finds + 1, "none of those is a find");
    run(2500);
    int done, inet;
    freedriver_tally(&done, &inet);
    check(done == 5 && inet == 1, "five networks checked, one with internet");
    hush();
    net("");
    check(last("NETST", d) && (d["inet"] | 0) == 1 && (d["portal"] | 0) == 1 && (d["fail"] | 0) == 3, "the phone's counts");
    /* a check the C5 begins of one never told of (its line lost on the way) */
    const nc_seen_t lost = ap(40, "Lost", -60);
    c5_st("join", &lost, 1);
    check(at(FDL_JOIN, "Lost"), "a network never told of is shown all the same");
    /* and one whose end never comes: the C5 stops talking */
    run(5200);
    check(!freedriver_checking_is(lost.b.bssid) && live().at != FDL_JOIN, "no word for 5 s: no check under way");
    net("off");
}

/* Heard is heard: the hop stands still while a check runs, and nothing goes off the list for that. */
static void test_heard(void)
{
    fresh();
    net("on");
    const nc_seen_t a = ap(1, "Slow", -60), b = ap(2, "Beside", -60);
    c5_seen(a), c5_seen(b);
    run(8000);
    c5_in(25000, "http", &a);                     /* 33 s since it was heard */
    check(freedriver_heard(freedriver_by(b.b.bssid)), "the one beside it, while a long check runs");
    c5_res(a, NC_NOUPLINK);
    c5_in(4000, "idle");
    check(freedriver_heard(freedriver_by(b.b.bssid)), "and until the scan has been round again");
    c5_in(16000, "idle");
    check(!freedriver_heard(freedriver_by(b.b.bssid)), "then not heard any more is not");
    /* the C5 gone quiet in the middle of a check: nothing stays heard for that */
    c5_seen(b);
    c5_st("http", &a);
    run(40000);
    check(!freedriver_heard(freedriver_by(b.b.bssid)), "nor with the C5 gone quiet in the middle of a check");
    c5_in(2000, "idle");
    net("off");
}

/* ------------------------------------------------------------ CHECK NOW */
static void test_press(void)
{
    fresh();
    const nc_seen_t a = ap(1, "Quiet", -91), b = ap(2, "Loud", -40);
    c5_seen(a), c5_seen(b);
    run(200);
    g_asks.clear();
    const uint32_t t0 = g_ms;
    net("one 02:00:00:00:00:01");
    run(1000);
    check(ones(a.b.bssid) >= 1 && g_asks[0].ms - t0 <= 20 && joins() == 0 && !freedriver_on(), "asked at once, for that one alone, CHECK left off");
    check(freedriver_asked(a.b.bssid) && !freedriver_asked(b.b.bssid) && at(FDL_LOOK, "Quiet"), "pressed: next");
    c5_in(3000, "join", &a, 2);
    check(at(FDL_JOIN, "Quiet") && head("CONNECTING"), "the C5 at it, with CHECK off");
    JsonDocument d;
    check(last("NETST", d) && (d["on"] | 1) == 0 && is(d, "st", "join") && is(d, "ssid", "Quiet"), "the phone sees it too");
    c5_res(a, NC_INET);
    g_asks.clear();
    run(3000);
    check(!freedriver_asked(a.b.bssid) && ones(a.b.bssid) == 0 && !g_asks.empty() && joins() == 0, "its result in: not asked for again");
    check(at(FDL_DONE, "Quiet") && live().res == NC_INET && head("CHECK OFF"), "its result up, CHECK still off");
    c5_in(12000, "listen");
    check(at(FDL_OFF, ""), "then CHECK IS OFF");
    /* the screen closed right after the press: the C5 is asked until its result, and told when it is over */
    freedriver_screen(false);
    g_asks.clear();
    freedriver_one(a.b.bssid);
    c5_in(3000, "join", &a, 1);
    check(ones(a.b.bssid) >= 3, "pressed, and the screen closed: still asked");
    c5_res(a, NC_PORTAL, "login.example");
    run(40);
    check(g_asks.back().flags == 0, "over: the C5 told at once");
    const size_t n = g_asks.size();
    run(5000);
    check(g_asks.size() == n, "and asked nothing more");
    /* never got to */
    freedriver_screen(true);
    c5_in(13000, "listen");
    freedriver_one(a.b.bssid);
    c5_in(19000, "idle");
    check(freedriver_asked(a.b.bssid) && !freedriver_missed(a.b.bssid)[0], "19 s: still next");
    c5_in(2000, "idle");
    check(!freedriver_asked(a.b.bssid) && !strcmp(freedriver_missed(a.b.bssid), "NOT HEARD") && !freedriver_missed(b.b.bssid)[0], "20 s: not heard, so it says");
    check(head("CHECK OFF") && at(FDL_OFF, ""), "and that is no fault");
    c5_in(8000, "listen");
    check(!freedriver_missed(a.b.bssid)[0], "for 8 s");
    /* another pressed in its place */
    freedriver_one(a.b.bssid);
    c5_in(1000, "join", &a, 1);
    freedriver_one(b.b.bssid);
    g_asks.clear();
    run(1500);
    check(freedriver_asked(b.b.bssid) && !freedriver_asked(a.b.bssid) && ones(b.b.bssid) >= 1 && ones(a.b.bssid) == 0, "another pressed: that one instead");
    c5_res(b, NC_NODHCP, "", "gave no address");
    check(!freedriver_asked(b.b.bssid), "and it is answered");
    /* a mode has the C5 for itself: a press would do nothing, and says why */
    run(2000, LINK_ROLE_PCAP);
    check(!strcmp(freedriver_unready(), "C5: PCAP"), "a capture runs: so it says");
    g_asks.clear();
    freedriver_one(a.b.bssid);
    run(3000, LINK_ROLE_PCAP);
    check(ones(a.b.bssid) == 0 && joins() == 0, "and the C5 is not asked to join");
    run(20000, LINK_ROLE_PCAP);
    c5_st("idle");
    run(40, LINK_ROLE_SURVEY);
    check(!freedriver_unready()[0], "over: it would");
    run(40, LINK_ROLE_IDLE, false, FDW_FPV);
    check(!strcmp(freedriver_unready(), "C5: FPV"), "FPV on the C5: so it says");
    run(40, LINK_ROLE_IDLE, false);
    check(!strcmp(freedriver_unready(), "C5 NOT READY"), "nobody on it, and no scanner yet: C5 NOT READY");
    run(40);
    /* an older C5 */
    freedriver_c5(false);
    g_asks.clear();
    net("one 02:00:00:00:00:01");
    freedriver_one(a.b.bssid);
    run(3000);
    check(g_asks.empty() && !freedriver_asked(a.b.bssid) && !strcmp(freedriver_unready(), "UPDATE THE C5"), "an older C5: a press asks nothing, and says why");
    freedriver_c5(true);
    for (const char *l : { "one", "one x", "one 02:00:00:00:00", "one 02:00:00:00:00:01:02", "one on" }) net(l);
    run(2000);
    check(ones(a.b.bssid) == 0 && joins() == 0 && !freedriver_on(), "half an address presses nothing");
}

/* ------------------------------------------------------------ the C5's own failures */
static void test_fault(void)
{
    fresh();
    const nc_seen_t a = ap(1, "Harbor", -50);
    c5_seen(a);
    net("on");
    run(100);
    c5_in(2000, "join", &a, 1);
    c5_in(2000, "fault", nullptr, 0, "radio: 3007");
    check(at(FDL_FAULT, "") && !strcmp(live().fault, "radio: 3007") && head("C5 FAULT"), "the C5's own failure is said, and which");
    check(freedriver_by(a.b.bssid)->res == NC_NONE, "and is none of the network's");
    JsonDocument d;
    check(last("NETST", d) && is(d, "st", "fault") && is(d, "err", "radio: 3007"), "the phone too");
    /* a press while it stands: the C5's word from before it had the press does not end it */
    freedriver_one(a.b.bssid);
    run(100);
    c5_st("fault", nullptr, 0, "radio: 3007");
    check(freedriver_asked(a.b.bssid), "a press outlives a word from before it");
    run(200);
    c5_in(3000, "join", &a, 1);
    c5_res(a, NC_INET);
    check(at(FDL_DONE, "Harbor") && live().res == NC_INET, "and is answered");
    /* with CHECK off, a press the C5 fails is said all the same */
    net("off");
    c5_in(14000, "listen");
    check(at(FDL_OFF, "") && head("CHECK OFF"), "off again");
    freedriver_one(a.b.bssid);
    run(200);
    c5_in(2000, "join", &a, 1);
    c5_st("mac", nullptr, 0, "address refused");
    check(!freedriver_asked(a.b.bssid) && !strcmp(freedriver_missed(a.b.bssid), "C5 FAULT") && at(FDL_FAULT, "") && head("C5 FAULT"), "pressed with CHECK off: C5 FAULT, not a silent end");
    hush();
    run(1100);
    check(last("NETST", d) && is(d, "st", "fault") && is(d, "err", "address refused") && (d["on"] | 1) == 0, "the phone too");
    c5_in(8000, "listen");
    check(at(FDL_OFF, "") && !freedriver_missed(a.b.bssid)[0], "for 8 s");
    check(freedriver_by(a.b.bssid)->res == NC_INET, "what was found stands");
}

/* ------------------------------------------------------------ what was found stands */
static void test_stands(void)
{
    fresh();
    net("on");
    const nc_seen_t a = ap(1, "Edge", -78);
    c5_seen(a);
    g_fix = true;
    c5_res(a, NC_INET, "", "", 1, 2000);
    const double la = g_lat;
    c5_in(400000, "idle");
    g_lat += 0.002;                               /* driven past its edge */
    hush();
    c5_res(a, NC_NOJOIN, "", "not heard any more", 3, 9000);
    const freedriver_row_t *r = freedriver_by(a.b.bssid);
    check(r->res == NC_INET && r->last == NC_NOJOIN && r->lat == la && r->took == 2000 && r->tries == 1, "a later try that did not get on leaves its internet, when and where it was found");
    check(at(FDL_DONE, "Edge") && live().res == NC_NOJOIN, "that try is said as what it was");
    JsonDocument d;
    check(last("NET", d) && is(d, "res", "inet") && is(d, "last", "nojoin") && is(d, "why", "not heard any more") && (d["age"] | 0) >= 400 && (d["lastage"] | -1) == 0, "the phone has both");
    run(2500);
    check(found("Edge") == 0, "still among those with internet");
    /* one that got on and found none does change it, and so does a portal */
    c5_res(a, NC_NOUPLINK, "", "DNS does not answer");
    check(r->res == NC_NOUPLINK && r->last == NC_NONE, "no internet there now");
    c5_res(a, NC_NODHCP, "", "gave no address");
    check(r->res == NC_NOUPLINK && r->last == NC_NODHCP, "no address: nothing new");
    c5_res(a, NC_PORTAL, "login.example");
    check(r->res == NC_PORTAL && r->last == NC_NONE && !strcmp(r->host, "login.example") && !r->why[0], "a sign-in page now");
    c5_res(a, NC_INET);
    check(r->res == NC_INET && !r->host[0], "and its internet again");
    net("off");
}

/* ------------------------------------------------------------ cut short on the move */
/* The road left a check no time: no answer of the network's, so it stays not checked yet, is counted as nothing, and
 * the live part, its row and the phone say what it was. */
static void test_cut(void)
{
    fresh();
    net("on");
    const nc_seen_t a = ap(1, "Corner", -70), b = ap(2, "Cafe", -70);
    c5_seen(a), c5_seen(b);
    const uint32_t finds = freedriver_finds(nullptr);
    c5_in(400, "join", &a, 1);
    c5_res(a, NC_NOJOIN, "", NC_WHY_PAST, 0, 420);
    const freedriver_row_t *r = freedriver_by(a.b.bssid);
    check(r->res == NC_NONE && !r->checkMs && r->last == NC_NOJOIN && !strcmp(r->why, NC_WHY_PAST), "driven past: not checked yet, that try kept");
    check(at(FDL_DONE, "Corner") && live().cut && live().got == 0, "said at once as what it was");
    JsonDocument d;
    check(last("NET", d) && is(d, "res", "") && is(d, "last", "nojoin") && is(d, "why", NC_WHY_PAST) && (d["lastage"] | -1) == 0, "the phone too");
    run(2500);
    int done, inet;
    freedriver_tally(&done, &inet);
    check(done == 0 && inet == 0, "counted as nothing");
    net("");
    check(last("NETST", d) && (d["fail"] | -1) == 0, "nor to the phone");
    /* how far it got is kept: an address never came, or a page */
    c5_in(300, "join", &b, 1);
    c5_in(900, "dhcp", &b);
    c5_res(b, NC_NOJOIN, "", NC_WHY_LATE, 1, 6000);
    check(at(FDL_DONE, "Cafe") && live().cut && live().got == 1, "cut short waiting for its address");
    c5_in(300, "join", &b, 1);
    c5_st("dhcp", &b);
    c5_st("http", &b);
    run(100);
    c5_res(b, NC_NOJOIN, "", NC_WHY_PAST, 1, 4000);
    check(live().cut && live().got == 2, "cut short at its page");
    /* heard again and checked in full: that is its result; then cut short once more, which undoes nothing */
    c5_res(b, NC_INET);
    check(live().at == FDL_DONE && !live().cut && freedriver_by(b.b.bssid)->res == NC_INET && freedriver_finds(nullptr) == finds + 1, "then a whole check");
    c5_res(b, NC_NOJOIN, "", NC_WHY_PAST, 0, 420);
    check(freedriver_by(b.b.bssid)->res == NC_INET && freedriver_by(b.b.bssid)->last == NC_NOJOIN && live().cut, "driven past again: its internet stands");
    /* one that said no is another thing, and so is one that went quiet under a full check */
    c5_res(a, NC_NOJOIN, "", "not heard any more", 3, 9000);
    check(r->res == NC_NOJOIN && r->last == NC_NONE && !live().cut, "not heard any more while we stood: DID NOT CONNECT");
    net("off");
}

/* ------------------------------------------------------------ whose the C5 is */
/* A module has it for itself: named on the screen and to the phone, at once and as it changes, and no check asked for. */
static void test_whose(void)
{
    static const struct { uint8_t who; const char *key, *head; bool scanner; } k[] = {
        { FDW_TALK, "talk", "C5: TALK", true }, { FDW_TALK_APP, "talkapp", "C5: TALK", true }, { FDW_SIGGEN, "siggen", "C5: SIGGEN", true },
        { FDW_PCAP, "pcap", "C5: PCAP", true }, { FDW_FOX, "fox", "C5: FOXHUNTER", true }, { FDW_FPV, "fpv", "C5: FPV", false },
        { FDW_SDR, "sdr", "C5: THE SDR", false }, { FDW_UPDATE, "update", "C5: AN UPDATE", false } };
    fresh();
    net("on");
    c5_in(2000, "idle");
    JsonDocument d;
    for (const auto &w : k) {
        hush();
        g_asks.clear();
        c5_st("busy");
        run(1500, LINK_ROLE_SURVEY, w.scanner, w.who);
        check(joins() == 0, w.key);
        check(last("NETST", d) && is(d, "st", w.scanner ? "busy" : "noc5") && is(d, "who", w.key), "the phone is told who");
        check(head(w.head) && strlen(w.head) <= 13 && !strcmp(freedriver_unready(), w.head), "the header and the button say who, in 13 characters at most");
        check(at(w.scanner ? FDL_PAUSED : FDL_NOC5, "") && live().who == w.who, "the live part too");
    }
    hush();
    c5_st("idle");
    run(1500);
    check(last("NETST", d) && is(d, "st", "idle") && is(d, "who", "?") && joins() >= 1 && !freedriver_unready()[0], "let go: the checks go on");
    /* from one module to another, both with no scanner on the C5 */
    run(1500, LINK_ROLE_IDLE, false, FDW_FPV);
    hush();
    run(1500, LINK_ROLE_IDLE, false, FDW_SDR);
    check(last("NETST", d) && is(d, "st", "noc5") && is(d, "who", "sdr"), "another takes it: told of though the state is the same");
    run(1500, LINK_ROLE_IDLE, false);
    check(last("NETST", d) && is(d, "st", "noc5") && is(d, "who", "") && head("C5 NOT READY"), "nobody has it and no scanner is up: that, and no name");
    /* TALK just closed: the C5 says busy a moment more, and it was TALK */
    run(1000, LINK_ROLE_SURVEY, true, FDW_TALK);
    c5_st("busy");
    run(1500);
    check(head("C5: TALK"), "the C5 still busy as TALK closes: still TALK's doing");
    c5_in(8000, "busy");
    check(head("PAUSED") && live().who == FDW_NONE, "still busy long after: nobody is named");
    /* Sky Spy: the checks run beside it, until it follows a drone (the C5 says so) */
    c5_st("idle");
    g_asks.clear();
    run(3000, LINK_ROLE_RID);
    check(joins() >= 2 && head("LOOKING"), "Sky Spy on: the checks go on");
    c5_st("busy");
    run(1500, LINK_ROLE_RID);
    check(head("C5: SKY SPY") && live().who == FDW_SKYSPY && last("NETST", d) && is(d, "who", "skyspy"), "until it follows a drone");
    /* CHECK off: the header says so, not whose the C5 is, unless no scanner runs at all */
    net("off");
    c5_st("listen");
    run(1500, LINK_ROLE_SURVEY, true, FDW_TALK);
    check(head("CHECK OFF") && !strcmp(freedriver_unready(), "C5: TALK"), "CHECK off with TALK open: off, and why a press would do nothing");
    /* pressed, and the C5 busy until the press is given up on: who had it, not that the network was not heard */
    const nc_seen_t a = ap(1, "Harbor", -50);
    c5_seen(a);
    run(2500, LINK_ROLE_RID);
    freedriver_one(a.b.bssid);
    for (int i = 0; i < 11; ++i) c5_st("busy"), run(2000, LINK_ROLE_RID);
    check(!freedriver_asked(a.b.bssid) && !strcmp(freedriver_missed(a.b.bssid), "C5: SKY SPY"), "a press it never got to: who had the C5");
    c5_st("listen");
    run(9000);
}

/* ------------------------------------------------------------ a find, once a network */
static void test_finds(void)
{
    fresh();
    net("on");
    const uint32_t f0 = freedriver_finds(nullptr);
    c5_res(ap(1, "Mall", -50), NC_INET);
    c5_res(ap(2, "Mall", -55), NC_INET);
    check(freedriver_finds(nullptr) == f0 + 1, "a mall's two access points: one find");
    run(400000);
    c5_res(ap(1, "Mall", -50), NC_INET);
    c5_res(ap(3, "Mall", -50), NC_INET);
    check(freedriver_finds(nullptr) == f0 + 1, "checked again later: none");
    c5_res(ap(4, "Other", -50), NC_PORTAL, "login.example");
    check(freedriver_finds(nullptr) == f0 + 1, "a portal is none");
    c5_res(ap(4, "Other", -50), NC_INET);
    const freedriver_row_t *f;
    check(freedriver_finds(&f) == f0 + 2 && f && !strcmp(f->ssid, "Other"), "signed in since: one");
    net("off");
}

/* ------------------------------------------------------------ a full table */
static void test_full(void)
{
    fresh();
    net("on");
    const nc_seen_t cur = ap(500, "Tried", -80), one = ap(501, "Pressed", -80), good = ap(502, "Good", -80);
    c5_seen(cur), c5_seen(one), c5_seen(good);
    c5_res(good, NC_INET);
    run(1000);
    c5_st("join", &cur, 1);
    freedriver_one(one.b.bssid);
    char t[16];
    for (int i = 0; i < 3 * FREEDRIVER_ROWS; ++i) {
        run(20);
        snprintf(t, sizeof t, "City %d", i);
        c5_seen(ap(1000 + i, t, -60));
        if (i % 50 == 49) c5_st("join", &cur, 1);
    }
    check(at(FDL_JOIN, "Tried") && freedriver_by(cur.b.bssid), "a city's networks come in: the one being tried stays");
    check(freedriver_by(one.b.bssid) && freedriver_by(good.b.bssid), "and the one pressed, and the one with internet");
    snprintf(t, sizeof t, "City %d", 3 * FREEDRIVER_ROWS - 1);
    run(2500);
    check(freedriver_count() == FREEDRIVER_ROWS && found("Good") == 0 && found(t) > 0, "the newest are there, the best first");
    for (int i = 0; i < freedriver_count(); ++i)
        for (int j = 0; j < i; ++j)
            if (freedriver_net(i)->r == freedriver_net(j)->r) check(false, "one row twice");
    net("off");
    net("one 02:00:00:00:01:f5");                 /* (0x1f5 = 501) */
    check(freedriver_asked(one.b.bssid), "its address as the app writes it");
    run(21000);
}

/* ------------------------------------------------------------ `net log`, `net list` */
static void test_log(void)
{
    fresh();
    for (int i = 0; i < 20; ++i) c5_res(ap(i, "Secret Name", -50 - i), i & 1 ? NC_INET : NC_PORTAL, i & 1 ? "" : "login.example", "", 1 + i % 3, 1000 + i);
    run(5000);
    hush();
    net("log");
    const std::string t = g_said.all;
    int n = 0;
    for (size_t p = 0; (p = t.find("NETLOG {", p)) != std::string::npos; ++p) ++n;
    check(n == 12 && t.find("OK net log 12 of 20") != std::string::npos, "the last twelve checks");
    check(t.find("Secret") == std::string::npos && t.find("login") == std::string::npos && t.find("02:00") == std::string::npos && t.find("020000") == std::string::npos, "no name, host or address in them");
    JsonDocument d;
    check(last("NETLOG", d) && is(d, "res", "inet") && (d["ms"] | 0) == 1019 && (d["rssi"] | 0) == -69 && (d["tries"] | 0) == 2 && (d["age"] | -1) == 5, "the newest last");
    /* what is heard now, as nameless: a weak one says so */
    c5_seen(ap(30, "Secret Name", -88));
    run(200);
    hush();
    net("log");
    n = 0;
    for (size_t p = 0; (p = g_said.all.find("NETAIR {", p)) != std::string::npos; ++p) ++n;
    check(n == 12 && g_said.all.find("Secret") == std::string::npos, "what is heard now, a dozen at most, no name");
    run(20000);
    c5_seen(ap(30, "Secret Name", -88));
    run(200);
    hush();
    net("log");
    n = 0;
    for (size_t p = 0; (p = g_said.all.find("NETAIR {", p)) != std::string::npos; ++p) ++n;
    check(n == 1 && last("NETAIR", d) && (d["rssi"] | 0) == -88 && (d["weak"] | 0) == 1 && is(d, "res", ""), "one under MIN SIGNAL says it is weak, those gone are not there");
    hush();
    net("list");
    run(3000);
    n = 0;
    for (size_t p = 0; (p = g_said.all.find("NET {", p)) != std::string::npos; ++p) ++n;
    check(n == 20 && last("NETDONE", d) && (d["n"] | 0) == 20, "net list: every access point checked");
}

/* ------------------------------------------------------------ what an app that looks is told */
static int told(const char *verb)                /* such lines since hush() */
{
    int n = 0;
    for (size_t p = 0; (p = g_said.all.find(std::string(verb) + " {", p)) != std::string::npos; ++p) ++n;
    return n;
}
static void test_look(void)
{
    fresh();
    const nc_seen_t a = ap(1, "Harbor", -60), b = ap(2, "Harbor", -70), f = ap(3, "Faint", -84);
    c5_seen(a), c5_seen(b), c5_seen(f);
    run(3000);
    check(told("NET") == 0, "nobody looks: a plain network is not told of");
    net("look 30");
    run(400);
    JsonDocument d;
    check(told("NET") == 3, "the page opened: those heard already");
    check(last("NET", d) && is(d, "ssid", "Faint") && is(d, "res", "") && (d["rssi"] | 0) == -84 && (d["seen"] | -1) == 3, "by name, how loud and how long ago");
    net("");
    check(last("NETST", d) && (d["open"] | 0) == 2, "how many networks, not access points");
    hush();
    run(5000);
    check(told("NET") == 0, "each once, until it is heard again");
    c5_seen(f);
    run(100);
    check(told("NET") == 1 && last("NET", d) && is(d, "ssid", "Faint") && (d["seen"] | -1) == 0, "heard again: told again");
    /* one checked before is told of as heard too, with what was found there */
    net("on");
    c5_res(a, NC_INET);
    run(2000);
    c5_seen(ap(1, "Harbor", -58));
    run(100);
    check(last("NET", d) && is(d, "ssid", "Harbor") && is(d, "res", "inet") && (d["rssi"] | 0) == -58 && (d["age"] | -1) == 2 && (d["seen"] | -1) == 0, "one checked: what was found, when, and heard now");
    net("off");
    /* a city's worth: paced, none lost; the list first */
    for (int i = 0; i < 40; ++i) c5_seen(ap(100 + i, "City", -70));
    hush();
    run(100);
    check(told("NET") <= 4, "a few at a time");
    run(1000);
    check(told("NET") == 40, "and every one");
    c5_seen(f);
    hush();
    net("list");
    run(60);
    check(told("NET") == 1 && last("NET", d) && is(d, "ssid", "Harbor"), "`net list` first");
    run(1500);
    check(told("NET") == 2 && last("NET", d) && is(d, "ssid", "Faint") && g_said.all.find("NETDONE") < g_said.all.find("Faint"), "then what was heard meanwhile");
    /* the page closed */
    net("look 0");
    hush();
    c5_seen(a), c5_seen(f);
    run(3000);
    check(told("NET") == 0, "the page closed: no more");
    c5_in(30000, "listen");
    hush();
    net("look 30");
    run(1000);
    check(told("NET") == 0, "opened again: what is not there any more is not told of");
    net("look 0");
}

/* Each try, and each network, as it comes, not by the next ten seconds. */
static void test_tries(void)
{
    fresh();
    net("on");
    const nc_seen_t a = ap(1, "First", -60), b = ap(2, "Second", -60);
    c5_seen(a), c5_seen(b);
    JsonDocument d;
    for (int t = 1; t <= 3; ++t) {
        hush();
        c5_st("join", &a, t);
        run(1100);
        check(last("NETST", d) && is(d, "st", "join") && is(d, "ssid", "First") && (d["try"] | 0) == t && told("NETST") == 1, "each try, once");
    }
    run(200);
    hush();
    c5_res(a, NC_NOJOIN, "", "did not answer (2)", 3);
    c5_st("join", &b, 1);                         /* (the next one's begins in the same moment) */
    run(1100);
    check(last("NETST", d) && is(d, "ssid", "Second") && (d["try"] | 0) == 1, "the next one's first");
    run(1100);
    check(told("NETST") == 1, "said once");
    c5_res(b, NC_INET);
    c5_in(2000, "idle");
    net("off");
}

/* The longest NET line there can be still goes out whole: a name that doubles as JSON, a portal's whole host, a
 * later join that failed, a place, and times of weeks. */
static void test_longest(void)
{
    fresh();
    g_fix = true;
    const double la = g_lat, lo = g_lon;
    g_lat = -89.123456, g_lon = -179.123456;
    const std::string name(32, '"'), host(64, 'w');
    const nc_seen_t a = ap(200, name.c_str(), -127, NC_IW_ASRA | 2, 165);
    net("on");
    c5_seen(a);
    c5_res(a, NC_PORTAL, host.c_str(), "", 3, 99999);
    c5_res(a, NC_NODHCP, "", "an address took too long", 3, 99999);
    g_ms += 2000000000u;                          /* 23 days on */
    hush();
    net("list");
    run(300);
    JsonDocument d;
    const size_t at = g_said.all.find("NET {"), end = g_said.all.find('\n', at);
    check(at != std::string::npos && end - at < 4 + 447 && last("NET", d), "the longest line goes out");
    check(is(d, "ssid", name.c_str()) && is(d, "host", host.c_str()) && is(d, "last", "nodhcp") && is(d, "ant", "paid public") && (d["seen"] | 0) > 1999000 && (d["age"] | 0) > 1999000, "and whole");
    printf("      the longest NET line: %d characters of 447\n", (int)(end - at - 4));
    g_lat = la, g_lon = lo;
    g_fix = false;
    net("off");
}

static void test_asks(void)
{
    /* the first minute after a start, nobody looking */
    run(60000);
    check(g_asks.empty() && !freedriver_on(), "a start asks the C5 for nothing, the check off");
    /* everything but `net on` */
    for (const char *l : { "", "list", "rssi 70", "retry 1", "again aa:bb:cc:00:00:01", "forget", "off", "offon", "on1", "look", "look x", "look -5" }) net(l);
    run(5000);
    check(joins() == 0 && !freedriver_on(), "no other line turns the check on");
    g_asks.clear();
    freedriver_again((const uint8_t *)"\xaa\xbb\xcc\0\0\1");
    freedriver_set_min_rssi(-60);
    freedriver_set_retry_min(5);
    run(5000);
    check(g_asks.empty(), "a setting alone asks for nothing");

    /* the Recon's screen: listening, and no more once it closes */
    freedriver_screen(true);
    run(10000);
    check(g_asks.size() >= 9 && joins() == 0, "the screen only listens");
    freedriver_screen(false);
    g_asks.clear();
    run(5000);
    check(g_asks.empty(), "the screen closed, nothing more is asked");

    /* the app's page */
    uint32_t t0 = g_ms;
    net("look 30");
    run(40000);
    check(!g_asks.empty() && g_asks[0].ms - t0 <= 20, "the app's page: asked at once");
    check(g_asks.size() >= 29 && g_asks.back().ms - t0 <= 30000 && joins() == 0, "the app's page only listens, for as long as it asked");
    g_asks.clear();
    for (int i = 0; i < 4; ++i) {
        net("look 30");
        run(20000);
    }
    uint32_t gap = 0;
    for (size_t i = 1; i < g_asks.size(); ++i) gap = max(gap, g_asks[i].ms - g_asks[i - 1].ms);
    check(gap && gap <= 1100, "kept open, it is asked without a gap");
    net("look 0");
    g_asks.clear();
    run(5000);
    check(g_asks.empty(), "look 0 stops");
    t0 = g_ms;
    net("look 99999");
    run(90000);
    check(!g_asks.empty() && g_asks.back().ms - t0 <= 60000, "a minute at most");
    g_asks.clear();

    /* the check, switched on: only while the C5 surveys or runs the Detector */
    net("on");
    run(5000);
    check(freedriver_on() && joins() == (int)g_asks.size() && joins() >= 4, "net on: the check's flag in every ask");
    for (uint8_t role : { LINK_ROLE_IDLE, LINK_ROLE_RID, LINK_ROLE_PCAP, LINK_ROLE_SIGGEN, LINK_ROLE_DETECT }) {
        g_asks.clear();
        run(5000, role);
        char what[80];
        snprintf(what, sizeof what, "the C5 in role %d", role);
        check(role == LINK_ROLE_DETECT || role == LINK_ROLE_RID ? joins() >= 4 : joins() == 0, what);
        if (role == LINK_ROLE_SIGGEN) check(g_asks.empty(), "SIGGEN is asked nothing");
    }
    /* beside a wardrive (or any module) most of the time is its; with FREEDRIVER itself open, here or in the app,
     * the checks go at their own pace */
    auto side = [](void) {
        int n = 0;
        for (const Ask &a : g_asks) n += !!(a.flags & LINK_NET_F_SIDE);
        return n;
    };
    g_asks.clear();
    run(5000);
    check(joins() >= 4 && side() == joins(), "FREEDRIVER not open anywhere: the checks run beside what does");
    freedriver_screen(true);
    g_asks.clear();
    run(5000);
    check(joins() >= 4 && side() == 0, "its screen open: they go at their own pace");
    freedriver_screen(false);
    net("look 30");
    run(200);
    g_asks.clear();
    run(5000);
    check(joins() >= 4 && side() == 0, "the app's page open: the same");
    net("look 0");
    run(1100);
    g_asks.clear();
    run(5000);
    check(joins() >= 4 && side() == joins(), "both closed: beside the rest again");
    /* a wardrive on: its guest, whoever looks */
    g_wd = true;
    freedriver_screen(true);
    net("look 30");
    run(200);
    g_asks.clear();
    run(5000);
    check(joins() >= 4 && side() == joins(), "a wardrive on: its guest, with both open too");
    net("look 0");
    freedriver_screen(false);
    g_wd = false;
    run(1100);
    /* how fast we move, in every ask: the C5 gives a check the time that leaves */
    const struct { bool motion; float mps; uint8_t say; } speeds[] = { { false, 0, LINK_NET_SPEED_NONE }, { true, 0, 0 }, { true, 0.2f, 1 },
                                                                      { true, 1.9f, 2 }, { true, 13.4f, 14 }, { true, 31, 31 }, { true, 400, 254 },
                                                                      { true, NAN, LINK_NET_SPEED_NONE }, { true, -1, LINK_NET_SPEED_NONE } };
    for (const auto &v : speeds) {
        g_motion = v.motion, g_mps = v.mps;
        g_asks.clear();
        run(3000);
        bool all = g_asks.size() >= 2;
        for (const Ask &a : g_asks) all = all && a.speed == v.say;
        check(all, "the speed in every ask: whole metres a second, rounded up, or not known");
    }
    g_motion = false;

    g_asks.clear();
    run(5000, LINK_ROLE_SURVEY, false);
    check(g_asks.empty(), "no scanner on the C5 (FPV, the SDR, an update): nothing asked");
    run(2000);

    /* off: told at once, the page open or not */
    g_asks.clear();
    t0 = g_ms;
    net("off");
    run(5000);
    check(g_asks.size() == 1 && g_asks[0].flags == 0 && g_asks[0].ms - t0 <= 20, "net off: the C5 told once, at once");
    freedriver_set(true);
    net("look 30");
    run(2000);
    g_asks.clear();
    t0 = g_ms;
    freedriver_set(false);
    run(5000);
    check(g_asks.size() >= 5 && joins() == 0 && g_asks[0].ms - t0 <= 20, "off with the page open: listening goes on, the check does not");

    /* a C5 from before FREEDRIVER: its STAT says so before anybody looks */
    run(60000);
    check(head("CHECK OFF") && !freedriver_old(), "a scanner that has it, the check off");
    freedriver_c5(false);
    g_asks.clear();
    freedriver_screen(true);
    net("look 30");
    net("on");
    freedriver_set(true);
    check(freedriver_old() && !freedriver_on() && head("UPDATE THE C5"), "an older C5: the check stays off, the header says why at once");
    run(20000);
    check(g_asks.empty() && !freedriver_on() && head("UPDATE THE C5"), "an older C5 is asked nothing, and the header does not change");
    run(2000, LINK_ROLE_IDLE, false);
    check(head("UPDATE THE C5"), "with FPV on it too");
    /* updated: the next STAT has it, and all works, the check still off */
    freedriver_c5(true);
    run(3000);
    check(g_asks.size() >= 2 && joins() == 0 && !freedriver_on() && head("CHECK OFF"), "updated: listening, the check still off");
    net("on");
    check(freedriver_on() && head("LOOKING"), "and switched on it looks, from the first moment");
    run(2000);
    /* an older one put back under a check that is on: off, not left on with nothing behind it */
    g_asks.clear();
    freedriver_c5(false);
    run(5000);
    check(!freedriver_on() && g_asks.empty() && head("UPDATE THE C5"), "an older C5 put back: the check goes off");
    freedriver_c5(true);
    run(5000);
    check(!freedriver_on() && joins() == 0, "and does not come back on by itself");
    /* one that has it and stops answering is another thing: said so, the check left on */
    net("on");
    run(8000);
    check(freedriver_on() && head("C5 SILENT") && joins() > 0, "no answer from a scanner that has it: C5 SILENT, the check left on");
    net("off");
    net("look 0");
    freedriver_screen(false);

    /* the clock's wrap at 49.7 days, in the middle of a look */
    run(60000);
    g_ms = 0xffffffffu - 10000u;
    run(40);
    g_asks.clear();
    net("look 30");
    run(40000);
    check(g_asks.size() >= 29 && g_asks.size() <= 31, "over the clock's wrap");
}

/* ------------------------------------------------------------ a press, and the pass it is made in */
/* The loop's pass after a press, or after the C5's word that it is at the one pressed, comes within the same
 * millisecond, an even one as often as an odd one: the one pressed is asked for all the same, never "NOT HEARD". */
static void test_same_ms(void)
{
    for (uint32_t odd = 0; odd < 2; ++odd) {
        fresh();
        const nc_seen_t a = ap(1, "Harbor", -52);
        c5_seen(a);
        run(100);
        g_ms = (g_ms & ~1u) + 2 + odd;
        freedriver_one(a.b.bssid);
        freedriver_tick(true, LINK_ROLE_SURVEY);
        check(freedriver_asked(a.b.bssid) && !*freedriver_missed(a.b.bssid), odd ? "pressed in an odd millisecond: asked for" : "pressed in an even millisecond: asked for");
        check(ones(a.b.bssid) == 1, "and the C5 told of it at once");
        for (int i = 0; i < 6; ++i) {             /* what it says of the check: each step, then every 2 s */
            run(500);
            g_ms = (g_ms & ~1u) + 2 + odd;
            c5_st(i < 2 ? "join" : i < 4 ? "dhcp" : "http", &a, 1);
            freedriver_tick(true, LINK_ROLE_SURVEY);
            check(freedriver_asked(a.b.bssid) && !*freedriver_missed(a.b.bssid), "its step said: still the one asked for");
        }
        c5_res(a, NC_INET);
        check(!freedriver_asked(a.b.bssid) && !*freedriver_missed(a.b.bssid), "over with its result");
    }
}

int main()
{
    test_asks();
    test_rows();
    test_steps();
    test_heard();
    test_press();
    test_same_ms();
    test_fault();
    test_stands();
    test_cut();
    test_whose();
    test_finds();
    test_full();
    test_log();
    test_look();
    test_tries();
    test_longest();
    /* everything the phone was told: run_tests.sh reads it back as JSON */
    hush();
    for (size_t p = 0, e; p < g_all.size(); p = e + 1) {
        e = g_all.find('\n', p);
        if (e == std::string::npos) e = g_all.size();
        const std::string l = g_all.substr(p, e - p);
        if (l.rfind("NET", 0) == 0) printf("LINE %s\n", l.substr(l.find('{')).c_str());
    }
    printf("%d checks passed, %d failed\n", n_ok, n_bad);
    return n_bad ? 1 : 0;
}
