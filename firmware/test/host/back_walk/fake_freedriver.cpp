// test/host/back_walk: stand-ins for FREEDRIVER's networks (freedriver.cpp keeps them from the C5's lines, and
// the host's ArduinoJson parses nothing): made-up ones, one of each thing a check can find, set with
// d_freedriver (world.cpp), in the screen's order, each with its place round the made-up GPS fix (fake_fleet.cpp):
// four of them this Recon's own, as of a car that stood while they were checked, and one with none;
// d_freedriver_old: a C5 from before FREEDRIVER; d_freedriver_live: what the check does now (FDL_*), and of
// which network. Out of a world: none heard, the check off. The check's switch, MIN SIGNAL and RETRY keep what
// the screen sets, as the board's do. Weak: a file built later that defines one wins.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "netcheck_core.h"
#include "freedriver.h"
#include "shell.h"
#include "ui_kit.h"

#define W __attribute__((weak))

static freedriver_row_t g_rows[FREEDRIVER_ROWS];
static freedriver_net_t g_nets[FREEDRIVER_ROWS];
static int g_n, g_rssi = -80, g_retry = 30, g_asked = -1, g_live = -1, g_liveNet, g_tries;
static bool g_on, g_old;
static uint32_t g_gen = 1;

void d_freedriver_old(void) { g_old = true; }
void d_freedriver_live(int at, int net, int tries) { g_live = at, g_liveNet = net, g_tries = tries; }

/* n networks, a result each in turn (INTERNET, PORTAL, NO UPLINK, NO DHCP, NO JOIN, its beacon's word). */
void d_freedriver(int n)
{
    static const struct { const char *name; uint8_t res; const char *host, *why; int iw; } k[] = {
        { "HARBOR GUEST", NC_INET, "", "", -1 },
        { "A NETWORK NAME OF 32 CHARACTERS.", NC_PORTAL, "login.portal.example", "", 0x12 },
        { "HarborMasterGuestWiFi", NC_NOUPLINK, "", "DNS does not answer", -1 },   /* one word, longer than a button's line */
        { "CAMPGROUND", NC_NODHCP, "", "gave no address", -1 },
        { "TRUCK STOP", NC_NOJOIN, "", "not heard any more", -1 },
        { "LIBRARY", NC_NONE, "", "", 0x03 },      /* its beacon does not vouch for the internet */
    };
    memset(g_rows, 0, sizeof g_rows);
    g_n = n < 0 ? 0 : n > FREEDRIVER_ROWS ? FREEDRIVER_ROWS : n;
    for (int i = 0; i < g_n; ++i) {
        freedriver_row_t &r = g_rows[i];
        const int kind = i * 6 / g_n;             /* in the screen's order: each result's together */
        const auto &e = k[kind];
        uint8_t b[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, (uint8_t)(i + 1) };
        memcpy(r.b, b, 6);
        if (!i || (i - 1) * 6 / g_n != kind) snprintf(r.ssid, sizeof r.ssid, "%s", e.name);   /* its first */
        else snprintf(r.ssid, sizeof r.ssid, "NETWORK %d", i + 1);
        r.ch = (uint8_t)(i & 1 ? 149 : 6);
        r.rssi = r.best = (int8_t)(-40 - 3 * i);
        r.iw = (int16_t)e.iw;
        r.res = e.res;
        r.dh = e.res == NC_PORTAL;
        snprintf(r.host, sizeof r.host, "%s", e.host);
        snprintf(r.why, sizeof r.why, "%s", e.why);
        r.checkMs = e.res == NC_NONE ? 0 : millis() - 300000u;
        r.took = e.res == NC_NONE ? 0 : 2400;
        r.tries = e.res == NC_NONE ? 0 : e.res == NC_NOJOIN ? 3 : 1;
        r.seenMs = millis() | 1u;
        static const struct { int e, n; } at[] = { { 62, 28 }, { 0, 0 }, { 0, 0 }, { -70, 22 }, { 0, 0 }, { -58, -20 },
                                                   { 36, -38 }, { 0, 0 }, { 0, 0 }, { 84, -18 }, { -26, 34 } };   /* metres */
        const int p = i % (int)(sizeof at / sizeof at[0]);
        r.fix = p != 8;
        if (r.fix) r.lat = 37.7749 + at[p].n / 111195.0, r.lon = -122.4194 + at[p].e / 87880.0;
        g_nets[i] = freedriver_net_t{ &r, (uint8_t)(1 + i % 3), !(r.b[5] & 1), r.rssi };
    }
    ++g_gen;
}

W void freedriver_screen(bool) {}
W bool freedriver_old(void) { return g_old; }
W bool freedriver_on(void) { return g_on; }
W void freedriver_set(bool on) { g_on = on && !g_old; }
W int freedriver_min_rssi(void) { return g_rssi; }
W void freedriver_set_min_rssi(int dbm) { g_rssi = dbm; }
W int freedriver_retry_min(void) { return g_retry; }
W void freedriver_set_retry_min(int m) { g_retry = m; }
W void freedriver_again(const uint8_t *) {}
W void freedriver_again_all(void) {}
W void freedriver_forget(void) { g_n = 0, ++g_gen; }
W int freedriver_count(void) { return g_n; }
W const freedriver_net_t *freedriver_net(int i) { return i >= 0 && i < g_n ? &g_nets[i] : nullptr; }
W const freedriver_row_t *freedriver_at(int i) { return i >= 0 && i < g_n ? &g_rows[i] : nullptr; }
W const freedriver_row_t *freedriver_by(const uint8_t *b)
{
    for (int i = 0; i < g_n; ++i)
        if (!memcmp(g_rows[i].b, b, 6)) return &g_rows[i];
    return nullptr;
}
W uint32_t freedriver_gen(void) { return g_gen; }
W bool freedriver_heard(const freedriver_row_t *r) { return r && !(r->b[5] & 1); }   /* every other one, heard still */
W const freedriver_row_t *freedriver_hear(const freedriver_row_t *r) { return freedriver_heard(r) ? r : nullptr; }
W float freedriver_dist(const freedriver_row_t *r, bool *here)
{
    const float d = r && r->fix ? (float)hypot((r->lat - 37.7749) * 111195.0, (r->lon + 122.4194) * 87880.0) : -1;
    if (here) *here = d >= 0 && d <= 30;
    return d;
}
/* A press (CHECK NOW) is the C5's next: it says so until the world changes. */
W void freedriver_one(const uint8_t *b) { g_asked = b[5]; }
W bool freedriver_asked(const uint8_t *b) { return g_asked == b[5]; }
W const char *freedriver_missed(const uint8_t *) { return ""; }
W const char *freedriver_unready(void) { return g_old ? "UPDATE THE C5" : ""; }
static bool busy_now(void) { return g_live >= FDL_JOIN && g_live <= FDL_WEB; }
W const char *freedriver_state(uint16_t *col, bool *busy)
{
    *busy = busy_now();
    *col = *busy ? C_ACCENT : C_TITLE;
    return g_old ? "UPDATE THE C5" : *busy ? (g_live == FDL_JOIN ? "CONNECTING" : g_live == FDL_ADDR ? "CONNECTED" : "TESTING") : g_on ? "LOOKING" : "CHECK OFF";
}
W void freedriver_live(freedriver_live_t *l)
{
    memset(l, 0, sizeof *l);
    l->at = (uint8_t)(g_old ? FDL_OLD : g_live >= 0 ? g_live : g_on ? FDL_LOOK : FDL_OFF);
    l->tries = (uint8_t)g_tries;
    l->fault = "radio: 3007";
    if (busy_now() || g_live == FDL_DONE) l->r = freedriver_at(g_liveNet);
    if (l->r) l->res = l->r->res;
}
W bool freedriver_checking_is(const uint8_t *b) { return busy_now() && freedriver_by(b) == freedriver_at(g_liveNet); }
W bool freedriver_checking_net(const freedriver_row_t *r) { return busy_now() && r == freedriver_at(g_liveNet); }
W int freedriver_open_heard(void) { return g_n; }
W void freedriver_tally(int *checked, int *inet)
{
    *checked = *inet = 0;
    for (int i = 0; i < g_n; ++i) *checked += g_rows[i].res != NC_NONE, *inet += g_rows[i].res == NC_INET;
}
W uint32_t freedriver_finds(const freedriver_row_t **last)
{
    if (last) *last = freedriver_at(0);
    return 0;
}
