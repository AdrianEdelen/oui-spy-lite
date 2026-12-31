/**
 * freedriver.cpp - FREEDRIVER on the S3: what the C5 hears and finds of open networks, kept for the
 * screen and told to the phone. See freedriver.h (and link_proto.h LINK_SCAN_NET for the C5's side).
 */
#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freedriver.h"
#include "link_proto.h"
#include "netcheck_core.h"
#include "rb_gps.h"
#include "rb_wardrive.h"
#include "shell.h"

#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone gets NET and NETST */
#include "ms_time.h"

#define FD_ASK_MS     1000u    /* the C5's lease is 3.5 s */
#define FD_ORDER_MS   2000u
#define FD_HEARD_MS   15000u
#define FD_SILENT_MS  5000u    /* asked this long with no NETST: something is wrong (an older scanner is told by its STAT) */
#define FD_ST_EVERY   10000u   /* NETST while the check is on, or the app looks */
#define FD_ST_GAP     1000u    /* NETST on a change: a second apart at most */
#define FD_OPEN_GAP   3000u    /* ... on a change of how many are heard, while the app looks */
#define FD_LOOK_MAX   60       /* `net look`: seconds at most, asked again while the app's page is open */
#define FD_LIST_PER   4        /* `net list`: lines per pass, a pass every 100 ms */
#define FD_ONE_MS     20000u   /* a press (freedriver_one): this long with the C5 not at it, and it is over */
#define FD_ONE_GAP    1500u    /* ... what the C5 says this soon after a press may be from before it had it */
#define FD_MISS_MS    8000u    /* a press that came to nothing: said so for this long */
#define FD_DONE_MS    12000u   /* a result stays the live one this long, or until the next check begins */
#define FD_HERE_M     30.0f    /* no further off than this is here, as far as a fix can tell */
#define FD_WHO_MS     5000u    /* the C5 still busy this soon after a module let it go: that one's doing (it says so every 2 s) */
#define FD_LOG_N      12

struct Keep {                                 /* in PSRAM, taken with the first network heard */
    freedriver_row_t rows[FREEDRIVER_ROWS];
    freedriver_net_t nets[FREEDRIVER_ROWS];
    nc_rank_t k[FREEDRIVER_ROWS];             /* order()'s own, while it makes nets again: k, o, t */
    uint8_t o[FREEDRIVER_ROWS];
    freedriver_net_t t[FREEDRIVER_ROWS];
};
static Keep *s_keep;
static freedriver_row_t *s_rows;              /* s_keep's */
static int s_n;
static freedriver_net_t *s_nets;              /* s_keep's: the networks, in the screen's order (order) */
static int s_nNets;
static uint32_t s_gen, s_orderGen, s_orderMs;
static bool s_loaded, s_on, s_screen;
static bool s_off;                            /* the check just switched off: the C5 to be told */
static uint32_t s_lookMs, s_lookFor;          /* `net look <s>`, the app's page open: since when, how long (0 not) */
static int s_minRssi = -80, s_retry = 30;
static uint8_t s_forget, s_forget1[6];
static uint32_t s_askMs, s_askSince;          /* the last ask; since when asked without a gap */
static uint32_t s_stMs;                       /* the C5's last NETST */
static char s_st[8] = "off";
static char s_cur[33];
static uint8_t s_curB[6];
static bool s_curOn;                          /* s_cur, s_curB: a check under way */
static uint32_t s_curMs;                      /* ... since */
static uint32_t s_quietMs, s_quietFor;        /* the last one's end, and how long the hop stood still for it */
static uint8_t s_try;                         /* which try to join it is, 0 not joining */
static char s_fault[24];                      /* the C5's own failure (NETST "e") */
static uint8_t s_doneB[6], s_doneRes;         /* the last result's network, and the result ... */
static uint8_t s_doneGot;                     /* ... and the step it came at: 0 connecting, 1 the address, 2 the pages */
static uint32_t s_doneMs;                     /* ... and when, 0 none */
static uint8_t s_one[6], s_missB[6];          /* the one a person pressed; the one pressed that came to nothing */
static uint32_t s_oneMs, s_missMs;            /* ... pressed, or last being checked; given up on: 0 not */
static bool s_oneAt, s_missFault;             /* ... the C5 was at it; its own radio failed it */
static uint8_t s_missWho;                     /* ... who had the C5 as it was given up on (FDW_*) */
static uint32_t s_finds;                      /* networks found to reach the internet */
static uint8_t s_findB[6];                    /* the newest */
struct LogRow {                               /* `net log`: a check, with no name */
    uint32_t ms, took;
    uint8_t res, ch, tries;
    int8_t rssi;
    char why[21];
};
static LogRow s_log[FD_LOG_N];
static uint32_t s_nLog;
static int s_c5n, s_c5open;
static bool s_scanner;
static int8_t s_has = -1;                     /* the scanner has FREEDRIVER: 1, 0 one from before it, -1 no STAT yet */
static uint8_t s_role = LINK_ROLE_IDLE;
static uint8_t s_who, s_whoWas;               /* who has the C5 for itself (FDW_*), and who had it last ... */
static uint32_t s_whoMs;                      /* ... until when */
static int s_listAt = -1, s_listN;
static uint32_t s_listMs;
static uint32_t s_dueMs;                      /* the last pass that told an app that looks what is heard */
static char s_said[8];
static uint8_t s_saidB[6], s_saidTry;         /* ... of the check under way: which network, which try */
static uint8_t s_saidWho;                     /* ... and who had the C5 */
static uint32_t s_saidMs;
static int s_saidOpen;

/* ------------------------------------------------------------ settings */
static void load(void)
{
    if (s_loaded) return;
    s_loaded = true;
    Preferences p;
    if (p.begin("recon-ui", true)) {
        int r = p.getUChar("fd_rssi", 80);
        int m = p.getUShort("fd_retry", 30);
        p.end();
        if (r >= 40 && r <= 95) s_minRssi = -r;
        if (m >= 1 && m <= 1440) s_retry = m;
    }
}

static void keep(void)
{
    Preferences p;
    if (!p.begin("recon-ui", false)) return;
    p.putUChar("fd_rssi", (uint8_t)-s_minRssi);
    p.putUShort("fd_retry", (uint16_t)s_retry);
    p.end();
}

bool freedriver_old(void) { return s_has == 0; }
bool freedriver_on(void) { return s_on; }
int freedriver_min_rssi(void) { load(); return s_minRssi; }
int freedriver_retry_min(void) { load(); return s_retry; }
void freedriver_screen(bool open) { s_screen = open; }

static void say_st(void);
static uint8_t whose(void);

void freedriver_set(bool on)
{
    load();
    if (on && freedriver_old()) return;             /* nothing to check with: a switch left on would do nothing */
    if (on == s_on) return;
    s_on = on;
    s_off = !on;
    if (on) s_forget |= LINK_NET_F_FORGET;        /* switched on: each network tried now, not when its wait is over */
    s_askMs = 0;                                  /* the C5 told at once */
    say_st();
}

/* Every STAT. One from before FREEDRIVER (its image put on again, or its first word after a start) ends a
 * check switched on before that was known. */
void freedriver_c5(bool has)
{
    s_has = has;
    if (!has) freedriver_set(false);
}

void freedriver_set_min_rssi(int dbm)
{
    load();
    if (dbm > 0) dbm = -dbm;
    if (dbm > -40) dbm = -40;
    if (dbm < -95) dbm = -95;
    if (dbm == s_minRssi) return;
    s_minRssi = dbm;
    keep();
    s_askMs = 0;
}

void freedriver_set_retry_min(int m)
{
    load();
    if (m < 1) m = 1;
    if (m > 1440) m = 1440;
    if (m == s_retry) return;
    s_retry = m;
    keep();
    s_askMs = 0;
}

void freedriver_again(const uint8_t *bssid)
{
    memcpy(s_forget1, bssid, 6);
    s_forget |= LINK_NET_F_FORGET1;
    s_askMs = 0;
}

void freedriver_again_all(void)
{
    s_forget |= LINK_NET_F_FORGET;
    s_askMs = 0;
}

/* ------------------------------------------------------------ one, pressed */
void freedriver_one(const uint8_t *bssid)
{
    load();
    if (freedriver_old()) return;
    memcpy(s_one, bssid, 6);
    s_oneMs = ms_stamp(millis());
    s_oneAt = false;
    s_missMs = 0;
    s_askMs = 0;
}

/* Over: its result is in, the C5 never got to it, or a step of the C5's own failed. The C5 told at once, as
 * of CHECK off. */
enum { ONE_SAID, ONE_MISSED, ONE_FAULT };
static void one_over(int how)
{
    if (!s_oneMs) return;
    s_oneMs = 0;
    s_askMs = 0;
    s_off = !s_on;
    if (how == ONE_SAID) return;
    s_missMs = ms_stamp(millis());
    s_missFault = how == ONE_FAULT;
    s_missWho = whose();
    memcpy(s_missB, s_one, 6);
}

static bool missed_lately(void) { return s_missMs && millis() - s_missMs < FD_MISS_MS; }

bool freedriver_asked(const uint8_t *b) { return s_oneMs && !memcmp(b, s_one, 6); }
static const char *has_text(uint8_t who);
const char *freedriver_missed(const uint8_t *b)
{
    if (!missed_lately() || memcmp(b, s_missB, 6)) return "";
    return s_missFault ? "C5 FAULT" : s_missWho ? has_text(s_missWho) : "NOT HEARD";
}

/* ------------------------------------------------------------ rows */
static bool alloc(void)
{
    if (s_keep) return true;
    s_keep = (Keep *)heap_caps_calloc(1, sizeof(Keep), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_keep) return false;
    s_rows = s_keep->rows;
    s_nets = s_keep->nets;
    return true;
}

static int find_row(const uint8_t *b)
{
    for (int i = 0; i < s_n; ++i)
        if (!memcmp(s_rows[i].b, b, 6)) return i;
    return -1;
}

/* A row for b: its own, a new one, or (all taken) the least worth keeping's: an open network never
 * checked nor named by its beacon before one that was, the one heard longest ago first; never the one
 * being checked now, nor the one pressed. */
static int row_for(const uint8_t *b)
{
    int i = find_row(b);
    if (i >= 0) return i;
    if (s_n < FREEDRIVER_ROWS) {
        i = s_n++;
    } else {
        int best = -1;
        for (int k = 0; k < s_n; ++k) {
            const freedriver_row_t &r = s_rows[k];
            if ((s_curOn && !memcmp(r.b, s_curB, 6)) || freedriver_asked(r.b)) continue;
            bool plain = r.res == NC_NONE && nc_iw_says(r.iw) <= NC_NONE;
            const uint32_t at = freedriver_newest(&r);
            if (best < 0) { best = k; continue; }
            const freedriver_row_t &o = s_rows[best];
            bool oplain = o.res == NC_NONE && nc_iw_says(o.iw) <= NC_NONE;
            const uint32_t oat = freedriver_newest(&o);
            if (plain != oplain ? plain : (int32_t)(oat - at) > 0) best = k;
        }
        i = best;
    }
    memset(&s_rows[i], 0, sizeof s_rows[i]);
    memcpy(s_rows[i].b, b, 6);
    s_rows[i].iw = -1;
    return i;
}

static void printable(char *out, const uint8_t *p, int n)
{
    for (int i = 0; i < n; ++i) out[i] = p[i] >= 0x20 && p[i] < 0x7f ? (char)p[i] : '?';
    out[n] = 0;
}

int freedriver_count(void) { return s_nNets; }
uint32_t freedriver_gen(void) { return s_gen; }
int freedriver_open_heard(void)                 /* none once the C5 no longer says: it listens only while asked */
{
    return s_stMs && millis() - s_stMs < FD_SILENT_MS ? s_c5open : 0;
}
/* How many networks are heard now, as the screen counts them; the C5's own count while their names are on the way. */
static int open_now(void)
{
    int n = 0;
    for (int i = 0; i < s_nNets; ++i) n += s_nets[i].heard;
    return s_nNets ? n : freedriver_open_heard();
}
static bool st_busy(const char *w)
{
    return !strcmp(w, "join") || !strcmp(w, "dhcp") || !strcmp(w, "dns") || !strcmp(w, "http");
}

bool freedriver_checking_is(const uint8_t *b)
{
    return s_curOn && millis() - s_stMs < FD_SILENT_MS && !memcmp(b, s_curB, 6);
}

/* Heard lately. The hop stands still while a check runs, and no other channel is heard: what was heard just
 * before it is not gone for that, until the hop has been round again. */
bool freedriver_heard(const freedriver_row_t *r)
{
    if (!r || !r->seenMs) return false;
    const uint32_t now = millis();
    uint32_t lately = FD_HEARD_MS;
    if (s_curOn) lately += now - s_curMs;
    else if (s_quietMs && now - s_quietMs < FD_HEARD_MS) lately += s_quietFor;
    return now - r->seenMs < lately;
}

static float dist_from(const freedriver_row_t *r, double la, double lo)
{
    const double k = M_PI / 180.0;
    double x = (r->lon - lo) * k * cos((r->lat + la) * 0.5 * k), y = (r->lat - la) * k;
    return (float)(sqrt(x * x + y * y) * 6371000.0);
}

float freedriver_dist(const freedriver_row_t *r, bool *here)
{
    double la, lo;
    float acc;
    if (here) *here = false;
    if (!r || !r->fix || !gpsFixNow(la, lo, acc)) return -1;
    const float d = dist_from(r, la, lo);
    if (here) *here = d <= FD_HERE_M || d <= acc;
    return d;
}

/* Two access points a person would call one network. */
static bool one_net(const freedriver_row_t &a, const freedriver_row_t &b)
{
    if (strcmp(a.ssid, b.ssid)) return false;
    return nc_one_net(a.ssid, b.ssid, freedriver_heard(&a), freedriver_heard(&b),
                      a.fix && b.fix ? dist_from(&a, b.lat, b.lon) : -1, freedriver_newest(&a), freedriver_newest(&b));
}

bool freedriver_checking_net(const freedriver_row_t *r)
{
    if (!r || !s_curOn || millis() - s_stMs >= FD_SILENT_MS) return false;
    const int i = find_row(s_curB);
    return i >= 0 && (&s_rows[i] == r || one_net(s_rows[i], *r));
}

const freedriver_row_t *freedriver_hear(const freedriver_row_t *r)
{
    if (!r || freedriver_heard(r)) return r;
    const freedriver_row_t *best = nullptr;
    for (int i = 0; i < s_n; ++i) {
        const freedriver_row_t &o = s_rows[i];
        if (&o != r && freedriver_heard(&o) && one_net(*r, o) && (!best || o.rssi > best->rssi)) best = &o;
    }
    return best;
}

/* By rank, the best first: an insertion sort, as there are a hundred at most, mostly in order. */
static void rank_sort(uint8_t *o, int n, const nc_rank_t *k)
{
    for (int i = 0; i < n; ++i) o[i] = (uint8_t)i;
    for (int i = 1; i < n; ++i) {
        const uint8_t v = o[i];
        int j = i - 1;
        while (j >= 0 && nc_rank_cmp(&k[o[j]], &k[v]) > 0) {
            o[j + 1] = o[j];
            --j;
        }
        o[j + 1] = v;
    }
}

/* Signals in steps of 8 dB: two about as loud keep their places from one beacon to the next. */
static int8_t loud(int rssi) { return (int8_t)((rssi - 4) / 8); }

/* The networks, made again: the access points by rank, each joined to the first of its network before it
 * (which got furthest, so it speaks for them), then the networks by rank, as loud as their loudest. */
static void order(void)
{
    const uint32_t now = millis();
    if (now - s_orderMs < FD_ORDER_MS || (s_orderGen == s_gen && now - s_orderMs < 15000)) return;   /* (heard-now changes with time) */
    s_orderMs = now;
    s_orderGen = s_gen;
    nc_rank_t *k = s_keep->k;
    uint8_t *o = s_keep->o;
    freedriver_net_t *t = s_keep->t;
    double la = 0, lo = 0;
    float acc;
    const bool fix = gpsFixNow(la, lo, acc);
    for (int i = 0; i < s_n; ++i) {
        const freedriver_row_t &r = s_rows[i];
        k[i].group = (uint8_t)nc_group(r.res, r.iw);
        k[i].heard = freedriver_heard(&r);
        k[i].rssi = loud(r.rssi);
        k[i].dist = fix && r.fix ? dist_from(&r, la, lo) : -1;
        k[i].ms = k[i].heard ? r.checkMs : freedriver_newest(&r);   /* (the last beacon's would turn two about as loud round) */
    }
    rank_sort(o, s_n, k);
    int n = 0;
    for (int i = 0; i < s_n; ++i) {
        const freedriver_row_t &r = s_rows[o[i]];
        const bool heard = k[o[i]].heard;
        int j = 0;
        while (j < n && !one_net(*t[j].r, r)) ++j;
        if (j == n) t[n++] = freedriver_net_t{ &r, 0, false, -127 };
        freedriver_net_t &w = t[j];
        ++w.n;
        if (heard && (!w.heard || r.rssi > w.rssi)) w.rssi = r.rssi;
        w.heard = w.heard || heard;
        if (!w.heard) w.rssi = w.r->rssi;
    }
    for (int i = 0; i < n; ++i) {
        const freedriver_row_t &r = *t[i].r;
        k[i].group = (uint8_t)nc_group(r.res, r.iw);
        k[i].heard = t[i].heard;
        k[i].rssi = loud(t[i].rssi);
        k[i].dist = fix && r.fix ? dist_from(&r, la, lo) : -1;
        k[i].ms = t[i].heard ? r.checkMs : freedriver_newest(&r);
    }
    rank_sort(o, n, k);
    for (int i = 0; i < n; ++i) s_nets[i] = t[o[i]];
    s_nNets = n;
}

const freedriver_net_t *freedriver_net(int i) { return i >= 0 && i < s_nNets ? &s_nets[i] : nullptr; }

const freedriver_row_t *freedriver_by(const uint8_t *b)
{
    const int i = find_row(b);
    return i >= 0 ? &s_rows[i] : nullptr;
}

void freedriver_tally(int *checked, int *inet)
{
    *checked = *inet = 0;
    for (int i = 0; i < s_nNets; ++i) {
        *checked += s_nets[i].r->res != NC_NONE;
        *inet += s_nets[i].r->res == NC_INET;
    }
}

uint32_t freedriver_finds(const freedriver_row_t **last)
{
    if (last) *last = s_finds ? freedriver_by(s_findB) : nullptr;
    return s_finds;
}

const freedriver_row_t *freedriver_at(int slot) { return s_rows && slot >= 0 && slot < s_n ? &s_rows[slot] : nullptr; }

/* ------------------------------------------------------------ lines */
static void mac_str(char *o, const uint8_t *b)
{
    snprintf(o, 18, "%02x:%02x:%02x:%02x:%02x:%02x", b[0], b[1], b[2], b[3], b[4], b[5]);
}

static bool parse_mac12(const char *s, uint8_t *b)
{
    return s && strlen(s) == 12 && nc_unhex(s, b, 6) == 6;
}

/* The phone's NET line for a row. */
static void say(freedriver_row_t &r)
{
    r.due = false;
    JsonDocument d;
    char m[18];
    mac_str(m, r.b);
    d["mac"] = m;
    d["ssid"] = r.ssid;
    d["ch"] = r.ch;
    d["rssi"] = r.rssi;
    d["res"] = nc_res_name(r.res);
    int says = nc_iw_says(r.iw);
    d["adv"] = says == NC_PORTAL ? "portal" : says == NC_NOUPLINK ? "unsure" : "";
    if (r.iw >= 0) d["ant"] = nc_ant_name(r.iw);
    if (r.host[0]) d["host"] = r.host;
    if (r.why[0]) d["why"] = r.why;
    if (r.checkMs) d["ms"] = r.took;
    if (r.checkMs && r.tries) d["tries"] = r.tries;
    if (r.last != NC_NONE) {
        d["last"] = nc_res_name(r.last);
        d["lastage"] = (millis() - r.lastMs) / 1000u;
    }
    if (r.dh) d["dh"] = 1;
    if (r.fix) {
        d["lat"] = serialized(String(r.lat, 6));
        d["lon"] = serialized(String(r.lon, 6));
    }
    uint32_t at = r.checkMs ? r.checkMs : r.seenMs;
    d["age"] = at ? (millis() - at) / 1000u : 0u;   /* (`net list` tells of it again, hours later) */
    if (r.seenMs) d["seen"] = (millis() - r.seenMs) / 1000u;
    char out[448];
    size_t n = serializeJson(d, out, sizeof out);
    if (!n || n >= sizeof out - 1) return;
    Serial.printf("NET %s\n", out);
    r.told = r.res != NC_NONE ? (uint8_t)(1 + r.res) : 0x80;
}

/* The C5 is asked to list the open networks: CHECK on, one pressed, the screen up, or the app's page open.
 * Nobody looking and CHECK off, it does nothing of FREEDRIVER's at all; an older scanner is never asked. */
static bool wanted(void) { return !freedriver_old() && (s_on || s_oneMs || s_screen || s_lookFor); }

/* The C5's role lets it join: the Detector's, Sky Spy's (the C5 itself says "busy" while that follows a drone), or
 * no mode's own. */
static bool role_free(uint8_t role) { return role == LINK_ROLE_SURVEY || role == LINK_ROLE_DETECT || role == LINK_ROLE_RID; }

/* ------------------------------------------------------------ who has the C5 */
static const struct { const char *name, *key; } k_who[FDW_N] = {   /* on the screens, and to the phone */
    { "", "" }, { "TALK", "talk" }, { "TALK", "talkapp" }, { "SIGGEN", "siggen" }, { "PCAP", "pcap" }, { "FOXHUNTER", "fox" },
    { "SKY SPY", "skyspy" }, { "FPV", "fpv" }, { "THE SDR", "sdr" }, { "AN UPDATE", "update" }
};
const char *freedriver_who_name(uint8_t who) { return k_who[who < FDW_N ? who : FDW_NONE].name; }

/* Who has it for itself, FDW_NONE nobody known. The C5 says "busy" 2 s after a module let it go, and while Sky Spy
 * follows a drone. */
static uint8_t whose(void)
{
    if (s_who) return s_who;
    if (!s_scanner) return FDW_NONE;
    if (s_role == LINK_ROLE_SIGGEN) return FDW_SIGGEN;
    if (s_role == LINK_ROLE_PCAP) return FDW_PCAP;
    if (strcmp(s_st, "busy")) return FDW_NONE;
    if (s_whoWas && millis() - s_whoMs < FD_WHO_MS) return s_whoWas;
    return s_role == LINK_ROLE_RID ? FDW_SKYSPY : FDW_NONE;
}

/* "C5: FOXHUNTER": for the header, and under a button. */
static const char *has_text(uint8_t who)
{
    static char t[16];
    snprintf(t, sizeof t, "C5: %s", freedriver_who_name(who));
    return t;
}

static const char *st_word(void)
{
    uint32_t now = millis();
    if (freedriver_old()) return "old";
    if (!s_scanner) return "noc5";
    if (wanted() && s_askSince && now - s_askSince > FD_SILENT_MS && now - s_stMs > FD_SILENT_MS) return "silent";
    if (!s_on && !s_oneMs) return missed_lately() && s_missFault ? "fault" : "off";   /* (a press it failed: said, CHECK off too) */
    if (s_who || !role_free(s_role)) return "busy";
    return !strcmp(s_st, "off") || !strcmp(s_st, "listen") ? "idle" : s_st;   /* (just switched on: its next word is on the way) */
}

/* ... with whose the C5 is, while it is not free. */
static bool st_held(const char *w) { return !strcmp(w, "busy") || !strcmp(w, "noc5"); }
static uint8_t st_who(const char *w) { return st_held(w) ? whose() : (uint8_t)FDW_NONE; }

static void say_st(void)
{
    load();
    int inet = 0, portal = 0, fail = 0;
    for (int i = 0; i < s_nNets; ++i) {
        const int res = s_nets[i].r->res;
        if (res == NC_INET) ++inet;
        else if (res == NC_PORTAL) ++portal;
        else if (res != NC_NONE) ++fail;
    }
    const char *w = st_word();
    char m[18];
    JsonDocument d;
    d["on"] = s_on ? 1 : 0;
    d["st"] = w;
    if (st_held(w)) d["who"] = k_who[whose()].key;
    d["ssid"] = s_curOn ? s_cur : "";
    if (s_curOn) {
        mac_str(m, s_curB);
        d["mac"] = m;
        if (s_try) d["try"] = s_try;
    }
    d["n"] = s_c5n;
    d["inet"] = inet;
    d["portal"] = portal;
    d["fail"] = fail;
    d["open"] = s_saidOpen = open_now();
    d["rssi"] = s_minRssi;
    d["retry"] = s_retry;
    if ((!strcmp(w, "mac") || !strcmp(w, "fault")) && s_fault[0]) d["err"] = s_fault;
    char out[320];
    size_t n = serializeJson(d, out, sizeof out);
    if (!n || n >= sizeof out - 1) return;
    Serial.printf("NETST %s\n", out);
    strlcpy(s_said, w, sizeof s_said);
    s_saidWho = st_who(w);
    if (s_curOn) memcpy(s_saidB, s_curB, 6), s_saidTry = s_try;
    s_saidMs = millis();
}

/* Since the last NETST: another word, another who, another network being checked, or another try to join it. */
static bool st_new(const char *w)
{
    return strcmp(w, s_said) || st_who(w) != s_saidWho || (s_curOn && (memcmp(s_curB, s_saidB, 6) || s_try != s_saidTry));
}

/* A check is over (its result in, or the C5 gone on): how long the hop stood still for it (freedriver_heard). */
static void cur_over(void)
{
    if (!s_curOn) return;
    s_curOn = false;
    s_try = 0;
    s_quietMs = ms_stamp(millis());
    s_quietFor = millis() - s_curMs;
}

/* The first of its network found to reach the internet: told of once (feedback.cpp). */
static void find_count(freedriver_row_t &r)
{
    if (r.found || r.res != NC_INET) return;
    bool known = false;
    for (int i = 0; i < s_n && !known; ++i) known = s_rows[i].found && one_net(s_rows[i], r);
    r.found = true;
    if (known) return;
    memcpy(s_findB, r.b, 6);
    ++s_finds;
}

static void on_seen(JsonDocument &d, bool result)
{
    uint8_t b[6];
    if (!parse_mac12(d["b"] | "", b) || !alloc()) return;
    uint8_t ss[32];
    int sl = nc_unhex(d["s"] | "", ss, sizeof ss);
    if (sl < 0) return;
    int i = row_for(b);
    freedriver_row_t &r = s_rows[i];
    uint32_t now = millis();
    printable(r.ssid, ss, sl);
    r.ch = (uint8_t)(d["ch"] | 0);
    int8_t rssi = (int8_t)(d["r"] | -127);
    r.iw = (int16_t)(d["iw"] | -1);
    double la, lo;
    float acc;
    bool fix = gpsFixNow(la, lo, acc);
    if (!result) {
        if (!r.seenMs || rssi > r.best) {         /* where it is loudest: its place, until a check gives one */
            r.best = rssi;
            if (fix && !r.checkMs) r.fix = true, r.lat = la, r.lon = lo;
        }
        r.rssi = rssi;
        r.seenMs = now ? now : 1;
        if (!r.told && nc_iw_says(r.iw) > NC_NONE) say(r);   /* its beacon names a portal, or does not vouch for the internet */
        else if (s_lookFor) r.due = true;         /* an app that looks: each one heard (tick) */
    } else {
        if (!now) now = 1;
        const uint8_t res = (uint8_t)nc_res_from(d["res"] | "");
        const uint32_t took = d["ms"] | 0u;
        const uint8_t tries = (uint8_t)(d["t"] | 0);
        r.rssi = rssi;
        if (rssi > r.best || !r.best) r.best = rssi;
        if (res != NC_NOJOIN) r.seenMs = now;     /* (it took us in: it was there) */
        strlcpy(r.why, d["why"] | "", sizeof r.why);
        if (nc_tells_less(res, r.res) || nc_cut(res, r.why)) {   /* (cut short on the move: nothing learned of it) */
            r.last = res;
            r.lastMs = now;
        } else {
            r.res = res;
            r.last = NC_NONE;
            strlcpy(r.host, d["h"] | "", sizeof r.host);
            r.took = took;
            r.tries = tries;
            r.dh = (uint8_t)(d["dh"] | 0);
            r.checkMs = now;
            if (fix) r.fix = true, r.lat = la, r.lon = lo;   /* where it was checked: within its reach */
        }
        LogRow &g = s_log[s_nLog++ % FD_LOG_N];
        g = LogRow{ now, took, res, r.ch, tries, r.rssi, "" };
        strlcpy(g.why, r.why, sizeof g.why);
        s_doneGot = !s_curOn || memcmp(b, s_curB, 6) || !strcmp(s_st, "join") ? 0 : !strcmp(s_st, "dhcp") ? 1 : 2;
        cur_over();
        if (st_busy(s_st)) strlcpy(s_st, "idle", sizeof s_st);   /* (its next word is on the way) */
        memcpy(s_doneB, b, 6);
        s_doneRes = res;
        s_doneMs = now;
        if (freedriver_asked(b)) one_over(ONE_SAID);
        find_count(r);
        say(r);
    }
    ++s_gen;
}

static void on_st(JsonDocument &d)
{
    const uint32_t now = millis();
    s_stMs = now;
    strlcpy(s_st, d["st"] | "off", sizeof s_st);
    strlcpy(s_fault, d["e"] | "", sizeof s_fault);
    uint8_t ss[32], b[6];
    const int sl = nc_unhex(d["s"] | "", ss, sizeof ss);
    if (st_busy(s_st) && sl > 0 && parse_mac12(d["b"] | "", b)) {
        if (!s_curOn || memcmp(b, s_curB, 6)) {   /* a check begins */
            cur_over();
            memcpy(s_curB, b, 6);
            printable(s_cur, ss, sl);
            s_curMs = now;
            s_curOn = true;
            if (find_row(b) < 0 && alloc()) {     /* (its NETSEEN lost on the way: the check is shown all the same) */
                freedriver_row_t &r = s_rows[row_for(b)];
                strlcpy(r.ssid, s_cur, sizeof r.ssid);
                r.rssi = -127;
                ++s_gen;
            }
        }
        s_try = (uint8_t)(d["t"] | 0);
        if (freedriver_asked(b)) s_oneMs = ms_stamp(now), s_oneAt = true;   /* it is at the one pressed */
    } else {
        cur_over();
        if ((!strcmp(s_st, "mac") || !strcmp(s_st, "fault")) && (s_oneAt || now - s_oneMs > FD_ONE_GAP))
            one_over(ONE_FAULT);                  /* the C5's own doing: said so, no more asked */
    }
    s_c5n = d["n"] | 0;
    s_c5open = d["open"] | 0;
}

void freedriver_line(uint8_t kind, const char *text, int len)
{
    JsonDocument d;
    if (deserializeJson(d, text, (size_t)len)) return;
    if (kind == LINK_LINE_NETSEEN) on_seen(d, false);
    else if (kind == LINK_LINE_NETRES) on_seen(d, true);
    else if (kind == LINK_LINE_NETST) on_st(d);
}

/* ------------------------------------------------------------ tick */
void freedriver_forget(void)
{
    s_n = 0;
    s_nNets = 0;
    s_doneMs = 0;
    s_nLog = 0;
    ++s_gen;
    freedriver_again_all();
}

/* How fast we move, for the C5 (link_proto.h link_net_ask_t): whole metres a second, rounded up. */
static uint8_t speed_now(void)
{
    float mps, crs;
    if (!gpsMotion(mps, crs) || !(mps >= 0)) return LINK_NET_SPEED_NONE;
    const int v = (int)ceilf(mps);
    return (uint8_t)(v < (int)LINK_NET_SPEED_NONE ? v : (int)LINK_NET_SPEED_NONE - 1);
}

void freedriver_tick(bool scanner, uint8_t role, uint8_t who)
{
    load();
    uint32_t now = millis();
    s_scanner = scanner;
    s_role = role;
    s_who = who < FDW_N ? who : (uint8_t)FDW_NONE;
    if (s_who) s_whoWas = s_who, s_whoMs = now;
    if (s_lookFor && now - s_lookMs >= s_lookFor) s_lookFor = 0;   /* the app's page closed, or the phone went */
    if (s_oneMs && now - s_oneMs > FD_ONE_MS) one_over(ONE_MISSED);
    if (s_curOn && now - s_stMs > FD_SILENT_MS) cur_over();        /* (it says where it is every 2 s) */
    if (s_rows) order();
    /* `net list`, paced */
    if (s_listAt >= 0 && now - s_listMs >= 100) {
        s_listMs = now;
        for (int k = 0; k < FD_LIST_PER && s_listAt >= 0; ++k) {
            if (!s_rows || s_listAt >= s_n) {
                Serial.printf("NETDONE {\"n\":%d}\n", s_listN);
                s_listAt = -1;
                break;
            }
            freedriver_row_t &r = s_rows[s_listAt++];
            if (r.res == NC_NONE && nc_iw_says(r.iw) <= NC_NONE) continue;
            say(r);
            ++s_listN;
        }
    }
    /* an app that looks: what is heard, paced as the list is, after it */
    if (s_lookFor && s_listAt < 0 && now - s_dueMs >= 100) {
        s_dueMs = now;
        for (int i = 0, k = 0; i < s_n && k < FD_LIST_PER; ++i)
            if (s_rows[i].due) say(s_rows[i]), ++k;
    }
    /* NETST: on a change (a second apart at most), every 10 s while the check is on or the app looks;
     * to an app that looks, how many open networks are heard as that changes too */
    const char *w = st_word();
    uint32_t said = now - s_saidMs;
    if ((st_new(w) && said >= FD_ST_GAP) || ((s_on || s_lookFor) && said >= FD_ST_EVERY) ||
        (s_lookFor && said >= FD_OPEN_GAP && open_now() != s_saidOpen)) say_st();
    bool want = scanner && wanted() && role != LINK_ROLE_SIGGEN;
    bool off = s_off && scanner && !freedriver_old();   /* a check under way stops at its next step, not when its lease runs out */
    s_off = false;
    if (!want) s_askSince = 0;
    if (want ? s_askMs && now - s_askMs < FD_ASK_MS : !off) return;
    if (want && !s_askSince) s_askSince = ms_stamp(now);
    s_askMs = ms_stamp(now);
    link_net_ask_t a;
    memset(&a, 0, sizeof a);
    a.flags = (uint8_t)((want ? LINK_NET_F_LIST : 0) | s_forget);
    const bool free = !s_who && role_free(role);
    if (s_on && free) a.flags |= LINK_NET_F_CHECK;
    /* beside a wardrive, whatever is on the screen, or beside any module while FREEDRIVER is not: most of the time is its */
    if (s_on && (wdOn() || (!s_screen && !s_lookFor))) a.flags |= LINK_NET_F_SIDE;
    if (s_oneMs && free) a.flags |= LINK_NET_F_ONE;
    a.speed = speed_now();
    a.min_rssi = (int8_t)s_minRssi;
    a.retry_min = (uint16_t)s_retry;
    memcpy(a.forget, s_forget1, 6);
    memcpy(a.one, s_one, 6);
    s_forget = 0;
    shell_link_send(LINK_T_SCAN, LINK_SCAN_NET, 0, (const uint8_t *)&a, (int)sizeof a);
}

const char *freedriver_state(uint16_t *col, bool *busy)
{
    const char *w = st_word();
    *busy = st_busy(w);
    *col = *busy ? C_ACCENT : C_TITLE;
    if (!strcmp(w, "old")) return "UPDATE THE C5";
    if (const uint8_t who = st_who(w)) return has_text(who);
    if (!strcmp(w, "noc5")) return "C5 NOT READY";   /* (its scanner is starting, or not heard) */
    if (!strcmp(w, "silent")) return "C5 SILENT";
    if (!strcmp(w, "busy")) return "PAUSED";
    if (!strcmp(w, "idle")) return "LOOKING";
    if (!strcmp(w, "join")) return "CONNECTING";
    if (!strcmp(w, "dhcp")) return "CONNECTED";
    if (!strcmp(w, "dns") || !strcmp(w, "http")) return "TESTING";
    if (!strcmp(w, "mac") || !strcmp(w, "fault")) {
        *col = C_RED;                             /* the C5's own Wi-Fi failed: no checks for a minute (an alert) */
        return "C5 FAULT";
    }
    return "CHECK OFF";
}

const char *freedriver_unready(void)
{
    const char *w = st_word();
    uint16_t col;
    bool busy;
    if (!strcmp(w, "old") || !strcmp(w, "noc5") || !strcmp(w, "silent")) return freedriver_state(&col, &busy);
    if (const uint8_t who = whose()) return has_text(who);
    return role_free(s_role) ? "" : "PAUSED";
}

void freedriver_live(freedriver_live_t *l)
{
    memset(l, 0, sizeof *l);
    const char *w = st_word();
    l->fault = s_fault;
    l->who = st_who(w);
    if (!strcmp(w, "old")) l->at = FDL_OLD;
    else if (!strcmp(w, "noc5")) l->at = FDL_NOC5;
    else if (!strcmp(w, "silent")) l->at = FDL_SILENT;
    else if (!strcmp(w, "busy")) l->at = FDL_PAUSED;
    else if (st_busy(w) && s_curOn && (l->r = freedriver_by(s_curB))) {
        l->at = !strcmp(w, "join") ? FDL_JOIN : !strcmp(w, "dhcp") ? FDL_ADDR : FDL_WEB;
        l->tries = s_try;
    } else if (!strcmp(w, "mac") || !strcmp(w, "fault")) l->at = FDL_FAULT;
    else if (s_doneMs && millis() - s_doneMs < FD_DONE_MS && (l->r = freedriver_by(s_doneB))) {
        l->at = FDL_DONE;
        l->res = s_doneRes;
        l->cut = nc_cut(s_doneRes, l->r->why);
        l->got = s_doneGot;
    }
    else if (!strcmp(w, "off")) l->at = FDL_OFF;
    else {
        l->at = FDL_LOOK;
        l->r = s_oneMs ? freedriver_by(s_one) : nullptr;
    }
}

/* ------------------------------------------------------------ console */
bool freedriver_console(const String &verb, const String &rest)
{
    if (verb != "net") return false;
    load();
    String r = rest;
    r.trim();
    r.toLowerCase();
    if (!r.length()) {
        say_st();
        return true;
    }
    if (r == "on" && freedriver_old()) {
        Serial.println("ERR net: the C5's firmware has no FREEDRIVER yet, update it");
        say_st();                                 /* (an app that showed it on sees it off) */
        return true;
    }
    if (r == "on" || r == "off") {
        bool was = s_on;
        freedriver_set(r == "on");
        Serial.printf("OK net %s\n", s_on ? "on" : "off");
        if (was == s_on) say_st();               /* (a change said it already) */
        return true;
    }
    if (r.startsWith("rssi ")) {
        int v = r.substring(5).toInt();
        if (v < 0) v = -v;
        if (v < 40 || v > 95) {
            Serial.println("ERR usage: net rssi <dBm>, -40 .. -95");
            return true;
        }
        freedriver_set_min_rssi(-v);
        Serial.printf("OK net rssi %d\n", s_minRssi);
        return true;
    }
    if (r.startsWith("retry ")) {
        int v = r.substring(6).toInt();
        if (v < 1 || v > 1440) {
            Serial.println("ERR usage: net retry <minutes>, 1 .. 1440");
            return true;
        }
        freedriver_set_retry_min(v);
        Serial.printf("OK net retry %d\n", s_retry);
        return true;
    }
    if (r == "look" || r.startsWith("look ")) {
        long s = r.length() > 5 && isdigit((unsigned char)r[5]) ? r.substring(5).toInt() : -1;
        if (s < 0) {
            Serial.println("ERR usage: net look <seconds, 0 stops>");
            return true;
        }
        if (s > FD_LOOK_MAX) s = FD_LOOK_MAX;
        if (s && !wanted()) s_askMs = 0;          /* the C5 asked at once */
        if (s && !s_lookFor)                      /* the page just opened: it is told of those heard already */
            for (int i = 0; i < s_n; ++i) s_rows[i].due = freedriver_heard(&s_rows[i]);
        s_lookMs = millis();
        s_lookFor = (uint32_t)s * 1000u;
        say_st();
        return true;
    }
    if (r == "list") {
        s_listAt = 0;
        s_listN = 0;
        s_listMs = 0;
        return true;
    }
    if (r == "forget") {
        freedriver_forget();
        Serial.println("OK net forget");
        return true;
    }
    const bool one = r.startsWith("one ");
    if (one || r.startsWith("again ")) {
        String m = r.substring(one ? 4 : 6);
        m.replace(":", "");
        m.replace("-", "");
        m.trim();
        uint8_t b[6];
        if (!parse_mac12(m.c_str(), b)) {
            Serial.printf("ERR usage: net %s <bssid>\n", one ? "one" : "again");
            return true;
        }
        if (!one) freedriver_again(b);
        else if (freedriver_old()) {
            Serial.println("ERR net: the C5's firmware has no FREEDRIVER yet, update it");
            return true;
        } else freedriver_one(b);
        Serial.printf("OK net %s\n", one ? "one" : "again");
        return true;
    }
    if (r == "log") {
        const uint32_t n = s_nLog < FD_LOG_N ? s_nLog : FD_LOG_N;
        for (uint32_t i = s_nLog - n; i != s_nLog; ++i) {
            const LogRow &g = s_log[i % FD_LOG_N];
            Serial.printf("NETLOG {\"res\":\"%s\",\"why\":\"%s\",\"ms\":%lu,\"rssi\":%d,\"ch\":%u,\"tries\":%u,\"age\":%lu}\n",
                          nc_res_name(g.res), g.why, (unsigned long)g.took, g.rssi, (unsigned)g.ch, (unsigned)g.tries,
                          (unsigned long)((millis() - g.ms) / 1000u));
        }
        /* and what is heard now, as nameless: why one is not checked (under MIN SIGNAL, or checked before) */
        for (int i = 0, k = 0; s_rows && i < s_n && k < FD_LOG_N; ++i) {
            const freedriver_row_t &g = s_rows[i];
            if (!freedriver_heard(&g)) continue;
            ++k;
            Serial.printf("NETAIR {\"rssi\":%d,\"ch\":%u,\"res\":\"%s\",\"weak\":%d,\"age\":%lu}\n", g.rssi, (unsigned)g.ch,
                          nc_res_name(g.res), g.rssi < s_minRssi ? 1 : 0, (unsigned long)((millis() - g.seenMs) / 1000u));
        }
        Serial.printf("OK net log %lu of %lu\n", (unsigned long)n, (unsigned long)s_nLog);
        return true;
    }
    Serial.println("ERR usage: net [on|off|one <bssid>|rssi <dBm>|retry <min>|list|look <s>|again <bssid>|forget|log]");
    return true;
}
