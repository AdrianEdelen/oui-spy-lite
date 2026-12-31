// gps_test: the onboard GPS receiver's NMEA as the C5 reads it (lib/recon_shell/src/gps_core.h)
// and which of its fixes the display takes (lib/oui_mesh/src/gps_gate.h), on a SAM-M10Q's own
// sentences at 9600 baud: a cold start, a fix, dropped and broken sentences, a loop that stalls
// (and one that stalls past the port's buffer), silence, the wrong rate, a receiver that starts
// again, one that sends GGA first; then the gate's runs, gaps and older C5 images.
//
// Positions here are made up (open ocean); nothing in this file is anyone's location.
#include "gps_core.h"
#include "gps_gate.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (c) ++g_pass;                                                      \
        else {                                                                \
            ++g_fail;                                                         \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

// ------------------------------------------------------------------ NMEA
static std::string nmea(const std::string &body)
{
    uint8_t c = 0;
    for (char ch : body) c ^= (uint8_t)ch;
    char t[8];
    snprintf(t, sizeof t, "*%02X\r\n", c);
    return "$" + body + t;
}

static std::string hms(int s)   // seconds of the day -> hhmmss.00
{
    char b[16];
    snprintf(b, sizeof b, "%02d%02d%02d.00", (s / 3600) % 24, (s / 60) % 60, s % 60);
    return b;
}

static const double LAT = 12.3456789, LON = -45.6789012;   // made up: the middle of the Atlantic

static std::string ddmm(double v, bool lat)
{
    double a = fabs(v);
    int d = (int)a;
    double m = (a - d) * 60.0;
    char b[24];
    if (lat) snprintf(b, sizeof b, "%02d%08.5f,%c", d, m, v < 0 ? 'S' : 'N');
    else snprintf(b, sizeof b, "%03d%08.5f,%c", d, m, v < 0 ? 'W' : 'E');
    return b;
}

struct Epoch {
    int t = 43200;          // seconds of the day
    bool timeKnown = true;
    bool fix = false;
    char mode = 'A';        // RMC's posMode
    int q = 1, sats = 9, nav = 3;
    double hdop = 1.02;
    int inviewGp = 10, inviewGa = 3;
    int cnBest = 41;        // the best C/N0 among them
    int trkGp = 8, trkGa = 2;
    int inviewGb = 8, trkGb = 6;
    bool ggaFirst = false;  // a receiver that sends GGA before RMC
    bool dropGga = false, dropRmc = false, breakRmc = false;
};

static std::string gsv(const char *tk, int inview, int trk, int best, int sig)
{
    // inview satellites, the first trk with a C/N0 (best first), 4 a sentence
    std::string out;
    int msgs = inview ? (inview + 3) / 4 : 1;
    for (int m = 1; m <= msgs; ++m) {
        char b[160];
        int o = snprintf(b, sizeof b, "%sGSV,%d,%d,%02d", tk, msgs, m, inview);
        for (int k = (m - 1) * 4; k < inview && k < m * 4; ++k) {
            int cn = k < trk ? best - k * 2 : 0;
            if (k < trk) o += snprintf(b + o, sizeof b - o, ",%02d,%02d,%03d,%02d", k + 1, 10 + k * 5, (k * 37) % 360, cn);
            else o += snprintf(b + o, sizeof b - o, ",%02d,%02d,%03d,", k + 1, 10 + k * 5, (k * 37) % 360);
        }
        snprintf(b + o, sizeof b - o, ",%d", sig);
        out += nmea(b);
    }
    return out;
}

static std::string epoch(const Epoch &e)
{
    std::string t = e.timeKnown ? hms(e.t) : "", date = e.timeKnown ? "071226" : "";
    std::string rmc, gga;
    if (e.fix) {
        rmc = nmea("GNRMC," + t + ",A," + ddmm(LAT, true) + "," + ddmm(LON, false) + ",0.012,," + date + ",,," +
                   std::string(1, e.mode) + ",V");
        char g[160];
        snprintf(g, sizeof g, "GNGGA,%s,%s,%s,%d,%02d,%.2f,123.4,M,-33.1,M,,", t.c_str(), ddmm(LAT, true).c_str(),
                 ddmm(LON, false).c_str(), e.q, e.sats, e.hdop);
        gga = nmea(g);
    } else {
        rmc = nmea("GNRMC," + t + ",V,,,,,,," + date + ",,,N,V");
        gga = nmea("GNGGA," + t + ",,,,,0,00,99.99,,,,,,");
    }
    if (e.breakRmc) rmc[20] ^= 0x01;   // a bit flipped on the way: its checksum is wrong
    std::string vtg = nmea("GNVTG,,T,,M,0.012,N,0.022,K," + std::string(e.fix ? "A" : "N"));
    char gsa[120];
    snprintf(gsa, sizeof gsa, "GNGSA,A,%d,05,13,15,18,23,,,,,,,,1.85,%.2f,1.54,1", e.nav, e.hdop);
    std::string out;
    if (e.ggaFirst && !e.dropGga) out += gga;
    if (!e.dropRmc) out += rmc;
    out += vtg;
    if (!e.ggaFirst && !e.dropGga) out += gga;
    out += nmea(gsa);
    out += gsv("GP", e.inviewGp, e.trkGp, e.cnBest, 1);
    out += gsv("GA", e.inviewGa, e.trkGa, e.cnBest - 3, 7);
    out += gsv("GB", e.inviewGb, e.trkGb, e.cnBest - 5, 1);
    out += nmea("GNGLL,,,,," + t + ",V,N");
    return out;
}

// ------------------------------------------------------- the port and loop
struct Sim {
    gps_rx_t r;
    std::deque<std::pair<uint32_t, char>> wire;   // bytes on the pin, with when each lands
    std::deque<char> buf;                         // the port's buffer (4096, as gps_open sets)
    uint32_t now = 0, lost = 0, rate = 9600, rxRate = 9600;
    struct Line { uint32_t at; std::string s; };
    std::vector<Line> out;
    std::vector<uint32_t> bauds;
    Sim() { gps_rx_init(&r, 0); }

    // the receiver sends s from t0 at its rate (10 bits a byte); on the wrong rate the port
    // reads garbage of about the same count
    uint32_t send(uint32_t t0, const std::string &s)
    {
        double t = t0;
        for (char c : s) {
            t += 10000.0 / rate;
            wire.push_back({ (uint32_t)t, c });
        }
        return (uint32_t)t;
    }
    // the loop runs every 2 ms, except while stalled(t)
    template <class F> void run(uint32_t until, F stalled)
    {
        for (; now <= until; ++now) {
            while (!wire.empty() && wire.front().first <= now) {
                char c = wire.front().second;
                if (rxRate != rate) c = (char)(0x80 | ((uint8_t)c * 7 + 3));   // the wrong rate: framing garbage, never '$' or '\n'
                if (buf.size() < 4096) buf.push_back(c);
                else ++lost;
                wire.pop_front();
            }
            if (now % 2 || stalled(now)) continue;
            uint32_t avail = (uint32_t)buf.size();
            for (uint32_t i = 0; i < avail; ++i) {
                char c = buf.front();
                buf.pop_front();
                gps_rx_byte(&r, c, now, avail - i - 1);
            }
            char line[256];
            uint32_t baud = 0;
            int n = gps_rx_tick(&r, now, line, sizeof line, &baud);
            if (n > 0) out.push_back({ now, std::string(line, n) });
            if (baud) {
                bauds.push_back(baud);
                rxRate = baud;
            }
        }
    }
    void run(uint32_t until)
    {
        run(until, [](uint32_t) { return false; });
    }
};

// a number in a line ({"key":value}); NAN when it has none
static double num(const std::string &s, const char *key)
{
    std::string k = std::string("\"") + key + "\":";
    size_t p = s.find(k);
    if (p == std::string::npos) return NAN;
    return atof(s.c_str() + p + k.size());
}
static bool has(const std::string &s, const char *frag) { return s.find(frag) != std::string::npos; }
static bool json_ok(const std::string &s)
{
    if (s.size() < 2 || s.front() != '{' || s.back() != '}' || s.size() > 255) return false;
    int q = 0;
    for (char c : s) q += c == '"';
    return q % 2 == 0;
}

// ------------------------------------------------------------------ tests
static void cold_start_then_fix()
{
    Sim s;
    uint32_t t = 400;   // the receiver's first second, 400 ms after the port opened
    // 25 s looking: no time at first, satellites found as it goes
    for (int i = 0; i < 25; ++i, t += 1000) {
        Epoch e;
        e.t = 43200 + i;
        e.timeKnown = i >= 6;
        e.fix = false;
        e.nav = 1;
        e.inviewGp = i < 3 ? 0 : 4 + i / 3;
        e.trkGp = i < 3 ? 0 : 2 + i / 4;
        e.inviewGa = i < 8 ? 0 : 3;
        e.trkGa = i < 8 ? 0 : 1;
        e.inviewGb = 0;
        e.trkGb = 0;
        e.cnBest = 22 + i;
        s.send(t, epoch(e));
    }
    s.run(t);
    int zero = 0, fix0 = 0;
    for (auto &l : s.out) {
        CHECK(json_ok(l.s));
        zero += has(l.s, "\"gps\":0");
        fix0 += has(l.s, "\"fix\":0");
    }
    CHECK(zero == 0);                       // it talked all along: never "no receiver"
    CHECK(fix0 >= 24 && fix0 <= 26);        // a line each second while it looks
    CHECK(s.r.bad == 0);
    // a second's line goes at its GGA, before its GSV: the sky it carries is the second before's
    const std::string &last = s.out.back().s;
    CHECK(num(last, "inview") == 4 + 23 / 3 + 3);
    CHECK(num(last, "trk") == 2 + 23 / 4 + 1);
    CHECK(num(last, "cn0") == 22 + 23);
    CHECK(num(last, "q") == 0 && num(last, "dim") == 1);
    // then a fix, 10 s of it
    size_t at = s.out.size();
    std::vector<uint32_t> rmcAt;
    for (int i = 0; i < 10; ++i, t += 1000) {
        Epoch e;
        e.t = 43225 + i;
        e.fix = true;
        rmcAt.push_back(t);
        s.send(t, epoch(e));
    }
    s.run(t + 50);
    int fixes = 0;
    for (size_t i = at; i < s.out.size(); ++i) {
        const std::string &l = s.out[i].s;
        CHECK(json_ok(l));
        if (!has(l, "\"fix\":1")) continue;
        ++fixes;
        CHECK(fabs(num(l, "lat") - LAT) < 1e-6 && fabs(num(l, "lon") - LON) < 1e-6);
        CHECK(num(l, "sats") == 9 && num(l, "q") == 1 && fabs(num(l, "hdop") - 1.0) < 0.05);
        // sent once its GGA is in: under 300 ms after its RMC began, its age that long
        double age = num(l, "age");
        CHECK(age >= 60 && age <= 300);
        // the time: the second it was taken, carried on by its age
        double utc = num(l, "utc"), sec = fmod(utc, 86400.0);
        CHECK(fabs(sec - (43225 + fixes - 1) - age / 1000.0) < 0.05);
    }
    CHECK(fixes == 10);                     // each second once, none twice
    // the first fix's dim: the GSA of the second before said 1 (no fix) or 3; a 3D fix after
    CHECK(num(s.out.back().s, "dim") == 3);
}

static void dropped_and_broken_sentences()
{
    Sim s;
    uint32_t t = 300;
    std::vector<int> want;   // per epoch: 1 a fix line, 0 none
    for (int i = 0; i < 12; ++i, t += 1000) {
        Epoch e;
        e.t = 50000 + i;
        e.fix = true;
        if (i == 3) e.dropGga = true;       // sent without it, 600 ms after its RMC
        if (i == 5) e.dropRmc = true;       // no RMC: the fix from its GGA
        if (i == 7) e.breakRmc = true;      // a bit flipped: dropped as one, the fix from its GGA
        s.send(t, epoch(e));
    }
    s.run(t + 1000);
    int fixes = 0, late = 0;
    for (auto &l : s.out) {
        CHECK(json_ok(l.s));
        if (!has(l.s, "\"fix\":1")) continue;
        ++fixes;
        CHECK(fabs(num(l.s, "lat") - LAT) < 1e-6);
        if (num(l.s, "age") >= 600) ++late;
    }
    CHECK(fixes == 12);                     // every second: a lost or broken RMC's place from its GGA
    CHECK(late == 1);                       // the one whose GGA never came, at 600 ms
    CHECK(s.r.bad == 1);                    // the broken RMC
    // no "no fix" line between fixes for one lost RMC: nothing went for 2 s
    for (auto &l : s.out) CHECK(!has(l.s, "\"gps\":0"));
}

static void merged_and_overlong_lines()
{
    Sim s;
    Epoch e;
    e.t = 60000;
    e.fix = true;
    std::string a = epoch(e);
    // the RMC's \r\n lost (bytes dropped): it runs into the VTG, whose '$' starts it over
    size_t p = a.find("\r\n");
    a.erase(p, 2);
    s.send(100, a);
    // a line of 150 characters with no '$' and no end: dropped whole
    s.send(1100, std::string(150, 'x') + "\r\n");
    e.t = 60002;
    uint32_t t = s.send(1400, epoch(e));
    s.run(t + 700);
    int fixes = 0;
    for (auto &l : s.out) fixes += has(l.s, "\"fix\":1");
    CHECK(fixes == 2);                      // the first second's RMC is gone, its place from its GGA; the third's whole
    CHECK(s.r.bad == 2);                    // the cut RMC, the overlong line
    CHECK(s.r.baud == 9600 && s.bauds.empty());
}

static void estimated_and_no_position()
{
    Sim s;
    Epoch e;
    e.t = 61000;
    e.fix = true;
    e.mode = 'E';                           // a dead-reckoned guess: not a fix
    uint32_t t = s.send(100, epoch(e));
    e.t = 61001;
    e.mode = 'N';
    t = s.send(1100, epoch(e));
    s.run(t + 700);
    for (auto &l : s.out) CHECK(!has(l.s, "\"fix\":1"));
    CHECK(!s.out.empty());
    // status A with empty position fields: not a fix either
    Sim s2;
    std::string b = nmea("GNRMC,120000.00,A,,,,,0.0,,071226,,,A,V") + nmea("GNGGA,120000.00,,,,,1,05,2.0,,,,,,");
    s2.send(100, b);
    s2.run(1000);
    for (auto &l : s2.out) CHECK(!has(l.s, "\"fix\":1"));
}

static void silence_and_wrong_rate()
{
    // silence from the start: nothing for 3 s, then {"gps":0} every 2 s, the rate kept
    Sim s;
    s.run(12000);
    CHECK(!s.out.empty());
    CHECK(s.out.front().at >= 3000);
    for (auto &l : s.out) CHECK(has(l.s, "\"gps\":0") && json_ok(l.s));
    CHECK(s.out.size() >= 4 && s.out.size() <= 6);
    CHECK(s.bauds.empty() && s.r.baud == 9600);
    // a fix, then the receiver stops: no fix line after it, ever; {"gps":0} after 5 s
    Sim f;
    uint32_t t = 200;
    for (int i = 0; i < 3; ++i, t += 1000) {
        Epoch e;
        e.t = 70000 + i;
        e.fix = true;
        f.send(t, epoch(e));
    }
    uint32_t lastRmc = t - 1000;
    f.run(t + 12000);
    for (auto &l : f.out)
        if (has(l.s, "\"fix\":1")) CHECK(l.at < lastRmc + 1000);
    bool quiet = false;
    for (auto &l : f.out)
        if (has(l.s, "\"gps\":0")) {
            quiet = true;
            CHECK(l.at >= lastRmc + 5000);
        }
    CHECK(quiet);
    // the receiver at 38400 while the port listens at 9600: garbage bytes, then the other rate
    Sim w;
    w.rate = 38400;                         // the receiver's
    w.rxRate = 9600;                        // the port's
    t = 100;
    for (int i = 0; i < 20; ++i, t += 1000) {
        Epoch e;
        e.t = 72000 + i;
        e.fix = true;
        w.send(t, epoch(e));
    }
    w.run(t + 600);
    CHECK(!w.bauds.empty() && w.bauds.front() == 38400);
    int fixes = 0;
    for (auto &l : w.out) fixes += has(l.s, "\"fix\":1");
    CHECK(fixes >= 10);                     // found at the right rate, its fixes read
    CHECK(w.r.baud == 38400 && w.bauds.size() == 1);
    uint32_t first = 0;
    for (auto &l : w.out)
        if (!first && has(l.s, "\"fix\":1")) first = l.at;
    printf("info: wrong rate: 38400 tried, the first fix line at %u ms (%u bytes read in all)\n", (unsigned)first, (unsigned)w.r.bytes);
    CHECK(first > 0 && first < 6000);
}

static void stalls()
{
    // the loop stalls 3.5 s (a busy C5): the port's buffer holds it; afterwards one fix line, the
    // newest, aged by the bytes that came after it
    Sim s;
    uint32_t t = 100;
    std::vector<uint32_t> rmc;
    for (int i = 0; i < 10; ++i, t += 1000) {
        Epoch e;
        e.t = 80000 + i;
        e.fix = true;
        rmc.push_back(t);
        s.send(t, epoch(e));
    }
    const uint32_t s0 = 4000, s1 = 7500;
    s.run(t + 700, [&](uint32_t n) { return n >= s0 && n < s1; });
    CHECK(s.lost == 0);
    int after = 0;
    for (auto &l : s.out) {
        if (l.at < s1 || l.at > s1 + 10 || !has(l.s, "\"fix\":1")) continue;
        ++after;
        // the newest RMC in the buffer began at 7100 (the epoch sent at 7100)
        double age = num(l.s, "age"), trueAge = (double)l.at - 7100;
        CHECK(fabs(age - trueAge) < 150);
        double sec = fmod(num(l.s, "utc"), 86400.0);
        CHECK(fabs(sec - (80007 + age / 1000.0)) < 0.2);
    }
    CHECK(after == 1);
    // a stall past the buffer (7 s): bytes lost, sentences cut; never a wrong fix
    Sim o;
    t = 100;
    for (int i = 0; i < 14; ++i, t += 1000) {
        Epoch e;
        e.t = 81000 + i;
        e.fix = true;
        o.send(t, epoch(e));
    }
    o.run(t + 700, [&](uint32_t n) { return n >= 2000 && n < 9000; });
    CHECK(o.lost > 0);
    for (auto &l : o.out)
        if (has(l.s, "\"fix\":1")) CHECK(fabs(num(l.s, "lat") - LAT) < 1e-6 && fabs(num(l.s, "lon") - LON) < 1e-6);
    int late = 0;
    for (auto &l : o.out) late += l.at > 9000 && has(l.s, "\"fix\":1");
    CHECK(late >= 4);                       // and it goes on after
    printf("info: stall past the buffer: %u bytes lost, %u sentences dropped\n", (unsigned)o.lost, (unsigned)o.r.bad);
}

static void receiver_restart()
{
    Sim s;
    std::string banner = nmea("GNTXT,01,01,02,u-blox AG - www.u-blox.com") + nmea("GNTXT,01,01,02,HW UBX 10 000A0000");
    s.send(500, banner);                    // its power-on start, in the port's first seconds: not counted
    Epoch e;
    e.t = 90000;
    e.fix = true;
    s.send(1000, epoch(e));
    s.send(10000, banner);                  // again 10 s on: its supply dipped
    e.t = 90010;
    uint32_t t = s.send(11000, epoch(e));
    s.run(t + 700);
    CHECK(s.r.mrst == 1);
    CHECK(num(s.out.back().s, "mrst") == 1);
}

static void gga_first_receiver()
{
    Sim s;
    uint32_t t = 100;
    for (int i = 0; i < 5; ++i, t += 1000) {
        Epoch e;
        e.t = 95000 + i;
        e.fix = true;
        e.ggaFirst = true;
        s.send(t, epoch(e));
    }
    s.run(t + 700);
    int fixes = 0;
    for (auto &l : s.out)
        if (has(l.s, "\"fix\":1")) {
            ++fixes;
            CHECK(num(l.s, "age") < 300);   // matched by time at its RMC, not left 600 ms
        }
    CHECK(fixes == 5);
}

static void gate()
{
    gps_gate_t g = {};
    uint32_t t = 0;
    // a cold start's first good fix (4+ satellites, HDOP 10): taken at once
    CHECK(gps_gate(&g, t += 1000, true, 1, 3, 6, 1.2f));
    CHECK(gps_gate_locked(&g, t));
    // taken: a weaker fix (2D, HDOP 15) still taken
    CHECK(gps_gate(&g, t += 1000, true, 1, 2, 3, 15.0f));
    // HDOP over 20, quality 6 (estimated) or no fix: not taken
    CHECK(!gps_gate(&g, t += 1000, true, 1, 3, 6, 25.0f));
    CHECK(!gps_gate(&g, t += 1000, true, 6, 3, 6, 1.2f));
    CHECK(!gps_gate(&g, t += 1000, false, 0, 1, 0, 99.0f));
    // back within 10 s: taken at once
    CHECK(gps_gate(&g, t += 3000, true, 1, 3, 6, 1.2f));
    // gone 12 s: the next good one taken, a weak one not
    t += 12000;
    CHECK(!gps_gate(&g, t, true, 1, 3, 3, 1.2f));
    CHECK(!gps_gate_locked(&g, t));
    CHECK(gps_gate(&g, t += 1000, true, 1, 3, 6, 1.2f));
    // from none: a 2D fix with 5 satellites (a car's first minutes) is taken at once
    gps_gate_t h = {};
    t = 100000;
    CHECK(gps_gate(&h, t += 1000, true, 1, 2, 5, 1.5f));
    // from none: three satellites or HDOP 12 wait, and break nothing
    gps_gate_t k = {};
    CHECK(!gps_gate(&k, t += 1000, true, 1, 3, 3, 1.5f));
    CHECK(!gps_gate(&k, t += 1000, true, 1, 3, 5, 12.0f));
    CHECK(gps_gate(&k, t += 1000, true, 1, 3, 5, 1.5f));
    // an older C5 image: no quality, no 2D/3D (-1): taken on satellites and HDOP alone
    gps_gate_t o = {};
    t = 200000;
    CHECK(gps_gate(&o, t += 1000, true, -1, -1, 7, 1.1f));
    // millis() wrapping past 2^32 while taken: still taken
    gps_gate_t w = {};
    t = 0xFFFFF000u;
    gps_gate(&w, t, true, 1, 3, 8, 1.0f);
    CHECK(gps_gate(&w, t += 1000, true, 1, 3, 8, 1.0f));
    CHECK(gps_gate(&w, t += 1000, true, 1, 3, 8, 1.0f));   // past the wrap
    CHECK(gps_gate(&w, t += 1000, true, 1, 3, 8, 1.0f));
    // dropped sentences at 9600 (a car's drive): a fix whose GGA went missing (q 0, HDOP 99) waits
    // before the first lock and is taken once locked; one whose GSA did (dim 0) is a fix
    gps_gate_t d = {};
    t = 300000;
    CHECK(!gps_gate(&d, t += 1000, true, 0, 0, 0, 99.0f));   // GGA lost, not locked: waits
    CHECK(gps_gate(&d, t += 1000, true, 1, 0, 7, 1.3f));     // GSA lost: taken
    CHECK(gps_gate(&d, t += 1000, true, 0, 0, 0, 99.0f));    // locked: a GGA lost is still taken
    CHECK(gps_gate(&d, t += 1000, true, 0, 1, 0, 99.0f));
    CHECK(gps_gate_locked(&d, t));
    // every other GGA lost from a cold start: locked on the first whole one
    gps_gate_t e = {};
    t = 400000;
    int took = 0;
    for (int i = 0; i < 10 && !took; ++i) {
        bool lost = !(i & 1);
        if (gps_gate(&e, t += 1000, true, lost ? 0 : 1, lost ? 0 : 3, lost ? 0 : 6, lost ? 99.0f : 1.4f)) took = i + 1;
    }
    CHECK(took == 2);
    // a GGA lost with no fix (RMC void) is no fix
    gps_gate_t v = {};
    CHECK(!gps_gate(&v, 500000, false, 0, 0, 0, 99.0f));
}

static void lines_fit_a_link_payload()
{
    // the widest a line can get, every number at its widest: under the link's 255
    gps_rx_t r;
    gps_rx_init(&r, 0);
    r.heardMs = r.ggaMs = r.gsaMs = 10000;
    r.fix = true;
    r.fixMs = 9999;
    r.lat = -89.1234567, r.lon = -179.1234567, r.utc = 4102444799.99;
    r.spd = 999.99f, r.crs = 359.9f, r.sats = 99, r.q = 6, r.dim = 3, r.hdop = 99.9f, r.mrst = 99;
    r.bad = 4294967295u;
    for (int i = 0; i < GPS_NSYS; ++i) r.sys[i] = { 99, 99, 99, 0, 0, 0, 10000 };
    char line[256];
    int n = gps_rx_line(&r, 10000, line, sizeof line);
    CHECK(n > 0 && n < 255);
    CHECK(json_ok(std::string(line, n)));
}

// searching, the receiver's sentences getting through only every 4 s (9600 baud overrun): the counts
// hold between them, never "1, 0, 3, 0" (the user, 2026-12-09); gone 10 s, they go
static void counts_hold_while_searching()
{
    Sim s;
    uint32_t t = 3500;
    for (int i = 0; i < 6; ++i, t += 4000) {
        Epoch e;
        e.t = 70000 + i * 4;
        e.fix = false;
        e.trkGp = 2 + i;             // more heard as it goes
        s.send(t, epoch(e));
    }
    s.run(t);
    int lines = 0, zero = 0, last = -1, down = 0;
    for (auto &l : s.out) {
        if (!has(l.s, "\"inview\"") || l.at < 4500) continue;
        ++lines;
        int trk = (int)num(l.s, "trk"), iv = (int)num(l.s, "inview");
        if (trk == 0 || iv == 0) ++zero;
        if (last >= 0 && trk < last) ++down;
        last = trk;
    }
    CHECK(lines >= 8);
    CHECK(zero == 0);                // never back to 0 between sentences
    CHECK(down == 0);                // only growing, as the receiver hears more
    // silence past the hold: the counts go
    s.run(t + 12000);
    const std::string &e = s.out.back().s;
    if (!has(e, "\"gps\":0") && !(num(e, "trk") <= 0 && num(e, "inview") <= 0)) printf("after silence: %s\n", e.c_str());
    CHECK(has(e, "\"gps\":0") || (num(e, "trk") <= 0 && num(e, "inview") <= 0));   // the receiver gone, or nothing held
}

int main()
{
    cold_start_then_fix();
    dropped_and_broken_sentences();
    merged_and_overlong_lines();
    estimated_and_no_position();
    silence_and_wrong_rate();
    stalls();
    receiver_restart();
    gga_first_receiver();
    gate();
    counts_hold_while_searching();
    lines_fit_a_link_payload();
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
