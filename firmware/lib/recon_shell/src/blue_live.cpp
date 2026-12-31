/**
 * blue_live.cpp - a firmware's live list (blue_live.h).
 *
 * Every list is drawn the same way: rows of two size-2 lines in blocks
 * (ui_kit.h), the newest at the top. Each visible row is hashed after it is
 * built and only a row whose hash changed is drawn again and sent; the
 * header the same. While the list is scrolled away from the top it holds
 * still: rows that arrive push the view down by as many, so what is on
 * screen stays on screen, and the header counts them. A held button zooms a
 * page's list (ui_zoom.h, top in, bottom out): bigger text, taller rows, fewer of them; the
 * parts marked minor (a row's time, a frame's length, an address that has
 * a name after it) are left out once zoomed in.
 *
 * The data stays where the modes and the mesh keep it (rb_live.h rings,
 * the DASH detection ring and drone table); this file only reads it, from
 * the shell loop. FOXHUNTER has its own screen (fox_hunt.cpp).
 */
#include "blue_live.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "det_kind.h"
#include "det_menu.h"
#include "launcher.h"
#include "rb_dash.h"
#include "rb_live.h"
#include "rb_mesh.h"
#include "rb_modectl.h"
#include "rb_wardrive.h"
#include "skyspy_map.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ui_pages.h"
#include "ui_zoom.h"
#include "c5_coscan.h"

/* ------------------------------------------------------------- layout */
#define LIST_Y   (UI_HDR_H + 2)
#define LIST_B   (UI_BODY_H - 1)         /* the list runs down to the bottom bar: the data is the screen */
#define ROW_H    24                      /* two lines of size-2 text, a hairline under them */
#define ROWS_MAX 7
#define LX0      UI_SAFE_X               /* text from here ... */
#define LX1      (LCD_W - UI_SAFE_X)     /* ... to here */
#define DL_DY    13                      /* detail lines */

enum { FD_CAP, FD_WD, FD_DET, FD_DRONE, FD_MESH };

struct Seg { char t[40]; char alt[24]; uint16_t c; bool minor, key; };
/* Nothing is cut: a part goes in whole or is left out (the detail has it all).
 * minor: left out once the list is zoomed in, and first when the line is too long;
 * key: the row's name (what it matched, a drone, a node): never left out, the other parts make
 * room for it, and one too long for its line takes both;
 * alt: a shorter form of t, drawn in its place when t would not go in (a detection's preset,
 * "TRACKER" for "Tracker: Samsung SmartTag") */
struct LvRow {
    Seg l[3];                            /* line 1, left to right */
    Seg r[2];                            /* line 1, right to left */
    Seg s, s2;                           /* line 2: left, right */
};

static bool s_active;
static const char *s_title = "";
static char s_id[12];
static void (*s_back)(void);
static int s_pages[2], s_npages, s_page;
static int s_top;                        /* first row on screen */
static uint32_t s_seq;                   /* ring feeds: last seen */
static int s_newSince;                   /* rows arrived while scrolled */
static uint32_t s_anchorMs;              /* DET: the top row while scrolled */
static char s_anchorMac[18];
static uint32_t s_hash[ROWS_MAX + 1], s_hdrHash, s_pHash;
static uint32_t s_lastMs, s_lastFull;
static bool s_dragging;
static int s_dragTop;
static int s_dragX0, s_dragY0, s_dragX, s_dragY;   /* a drag sideways is a swipe (the list is all drag area) */
static ui_zoom_t s_zoom[FD_MESH + 1];    /* each page's zoom (ui_zoom.h), for the session */
/* detail */
static bool s_detail;
static int s_dTop;                       /* first detail line on screen */
static int s_dLines;
static RbLiveRow *s_dRow;                /* the row as it was (PSRAM) */
static DashDet s_dDet;
static char s_dKey[18];                  /* a drone by MAC, a node by ID: live */
static DashDrone *s_drones[DASH_DRONES];
static int s_ndrones;
static DashNode *s_nodes[DASH_NODES];
static int s_nnodes;
static void nodesRefresh(void) { s_nnodes = dash_nodes(s_nodes); }

/* The theme (ui_kit.h): the accent tags and draws lines, the title colour names things,
 * white is the data, dim what is secondary; red only for an alert (a drone up, a deauth, a
 * node gone, a fault), yellow only for held. A signal is a number, white. */
static uint16_t rssiColor(int r) { (void)r; return C_WHITE; }

static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
    return h;
}

static void hms(char *o, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    snprintf(o, n, "%02lu:%02lu:%02lu", (unsigned long)(s / 3600 % 100), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
}

static void ago(char *o, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s < 60) snprintf(o, n, "%luS", (unsigned long)s);
    else if (s < 3600) snprintf(o, n, "%luM", (unsigned long)(s / 60));
    else snprintf(o, n, "%luH", (unsigned long)(s / 3600));
}

static void seg(Seg &g, uint16_t c, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void seg(Seg &g, uint16_t c, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g.t, sizeof(g.t), fmt, ap);
    va_end(ap);
    g.c = c;
}

static const char *company(uint16_t id)
{
    switch (id) {
    case 0x004C: return "APPLE";
    case 0x0006: return "MICROSOFT";
    case 0x00E0: return "GOOGLE";
    case 0x0075: return "SAMSUNG";
    case 0x0087: return "GARMIN";
    case 0x0157: return "HUAMI";
    case 0x038F: return "XIAOMI";
    case 0x0059: return "NORDIC";
    case 0x02E5: return "ESPRESSIF";
    case 0x0171: return "AMAZON";
    case 0x046D: return "LOGITECH";
    case 0x0499: return "RUUVI";
    case 0x0822: return "ADAFRUIT";
    case 0x09C8: return "XUNTONG";
    default: return NULL;
    }
}

static const char *uaType(uint8_t t)
{
    static const char *k[] = { "UNKNOWN", "PLANE", "MULTIROTOR", "GYROPLANE", "VTOL", "ORNITHOPTER", "GLIDER", "KITE",
                               "BALLOON", "AIRSHIP", "PARACHUTE", "ROCKET", "TETHERED", "GROUND", "OTHER" };
    return t < 15 ? k[t] : "OTHER";
}

static const char *ridStatus(uint8_t s)
{
    static const char *k[] = { "UNDECLARED", "GROUND", "AIRBORNE", "EMERGENCY", "RID FAILURE" };
    return s < 5 ? k[s] : "?";
}

static bool isBcast(const char *m) { return !strcasecmp(m, "ff:ff:ff:ff:ff:ff"); }

/* ------------------------------------------------------------- feeds */
static int feedFor(const char *id)
{
    if (!strcmp(id, "pcap") || !strcmp(id, "blesniff")) return FD_CAP;
    if (!strcmp(id, "detector") || !strcmp(id, "flock-wifi") || !strcmp(id, "axeoff")) return FD_DET;
    if (!strcmp(id, "skyspy")) return FD_DRONE;
    if (!strcmp(id, "mesh")) return FD_MESH;
    return -1;
}

static int feed(void) { return s_npages ? s_pages[s_page] : -1; }

/* DETECTOR, FLOCK-YOU and AXEOFF read the DASH ring, which holds every hit, this node's and the
 * mesh's, whatever caught it. Each lists its own kind (det_kind.h): AXEOFF Axon devices only,
 * FLOCK-YOU Flock-You's hits only, DETECTOR every detection; none of them FOXHUNTER's target
 * reports, a hunt rather than a detection. want: 0 every detection, else a DK_* bit. */
static uint8_t s_detWant;                /* the open list's */

static uint8_t detWantFor(const char *id)
{
    if (!strcmp(id, "axeoff")) return DK_AXON;
    if (!strcmp(id, "flock-wifi")) return DK_FLOCK;
    return 0;
}

static bool detKeeps(uint8_t want, const DashDet &d)
{
    return !(d.kind & DK_FOX) && (!want || (d.kind & want));
}

bool blue_live_det_shows(const char *id, const DashDet &d)
{
    return feedFor(id) != FD_DET || detKeeps(detWantFor(id), d);
}

static int detCount(uint8_t want)
{
    int n = 0;
    for (int i = 0; i < dash_det_count(); ++i) {
        const DashDet *d = dash_det_at(i);
        if (d && detKeeps(want, *d)) ++n;
    }
    return n;
}

/* The k-th hit the list keeps, newest first. */
static const DashDet *detAt(int k, uint8_t want)
{
    if (k < 0) return NULL;
    for (int i = 0; i < dash_det_count(); ++i) {
        const DashDet *d = dash_det_at(i);
        if (d && detKeeps(want, *d) && k-- == 0) return d;
    }
    return NULL;
}

static int count(int f)
{
    switch (f) {
    case FD_CAP: return rb_live_count(RBL_MODE);
    case FD_WD: return rb_live_count(RBL_WD);
    case FD_DET: return detCount(s_detWant);
    case FD_DRONE: return s_ndrones;
    case FD_MESH: return s_nnodes;
    }
    return 0;
}

/* A capture or wardrive row. */
static void capRow(const RbLiveRow &e, bool wd, LvRow &o)
{
    char t[12];
    hms(t, sizeof(t), e.ms);
    seg(o.l[0], C_DIM, "%s", t);
    o.l[0].minor = o.r[1].minor = true;    /* zoomed in: no time, no length */
    if (e.kind == RBL_K_BLE) seg(o.l[1], C_ACCENT, "%s", e.ch ? "" : "BLE");
    else if (e.kind == RBL_K_154) seg(o.l[1], C_ACCENT, "Z%u", e.ch);
    else seg(o.l[1], C_ACCENT, "%s%u", e.ch > 14 ? "5G" : "C", e.ch);
    if (e.kind == RBL_K_BLE && e.ch) seg(o.l[1], C_ACCENT, "B%u", e.ch);
    uint16_t tc = C_WHITE;
    if (wd) tc = e.flags & RBL_F_NEW ? C_TITLE : C_WHITE;
    else if (e.kind == RBL_K_WIFI) {
        if (!strncmp(e.type, "BEACON", 6) || !strncmp(e.type, "PROBE", 5)) tc = C_ACCENT;
        else if (!strcmp(e.type, "DEAUTH") || !strcmp(e.type, "DISASSOC")) tc = C_RED;
        else if (!strncmp(e.type, "QOS", 3) || !strncmp(e.type, "DATA", 4) || !strcmp(e.type, "NULL")) tc = C_WHITE;
        else tc = C_DIM;
    } else tc = C_WHITE;
    seg(o.l[2], tc, "%s%s", e.type, wd && (e.flags & RBL_F_NEW) ? " NEW" : "");
    o.l[2].key = true;
    seg(o.r[0], rssiColor(e.rssi), "%d", e.rssi);
    if (!wd) seg(o.r[1], C_DIM, "%uB", e.len);
    /* line 2: who, and the SSID / name, else where it went */
    if (e.name[0]) {
        seg(o.s, C_WHITE, "%s", e.src[0] ? e.src : e.bssid);
        seg(o.s2, C_TITLE, "%s", e.name);
        o.s.minor = true;                  /* zoomed in: the name alone */
    } else if (e.kind == RBL_K_BLE) {
        const char *co = e.pan ? company(e.pan) : NULL;
        seg(o.s, C_WHITE, "%s", e.src);
        if (co) seg(o.s2, C_DIM, "%s", co);
        else if (e.pan) seg(o.s2, C_DIM, "MFR %04X", e.pan);
        else seg(o.s2, C_DIM, "%s", e.flags & RBL_F_RANDOM ? "RANDOM" : "PUBLIC");
    } else if (e.src[0] && strcmp(e.src, "-")) {
        seg(o.s, C_WHITE, "%s", e.src);
        seg(o.s2, C_DIM, ">%s", isBcast(e.dst) ? "BCAST" : e.dst[0] ? e.dst + (strlen(e.dst) > 8 ? strlen(e.dst) - 8 : 0) : "-");
    } else {
        seg(o.s, C_WHITE, ">%s", isBcast(e.dst) ? "BROADCAST" : e.dst[0] ? e.dst : "-");
    }
}

static void detRow(const DashDet &d, LvRow &o)
{
    char t[12], self[7];
    hms(t, sizeof(t), d.ms);
    rbmesh_self_id(self);
    /* the theme's two colours (ui_kit.h): the accent tags the radio, the title colour names
     * what it matched (red only while it is a fresh alert); the device white, the rest dim */
    seg(o.l[0], C_DIM, "%s", t);
    o.l[0].minor = true;                   /* zoomed in: no time */
    seg(o.l[1], C_ACCENT, "%s", d.wifi ? "WIFI" : "BLE");
    o.l[1].minor = true;                   /* zoomed in: what it matched has the room (the detail has the radio) */
    const char *desc = d.desc[0] ? d.desc : dash_type_code(d.type);
    seg(o.l[2], d.isNew ? C_RED : C_TITLE, "%s", desc);
    o.l[2].key = true;
    /* a preset's filter is "<preset>: <signature>": the preset alone where the whole would not go in
     * (the detail has all of it) */
    const char *colon = strstr(desc, ": ");
    if (colon && colon > desc) snprintf(o.l[2].alt, sizeof(o.l[2].alt), "%.*s", (int)(colon - desc), desc);
    for (char *p = o.l[2].t; *p; ++p) *p = (char)toupper((unsigned char)*p);     /* the screen's capitals */
    for (char *p = o.l[2].alt; *p; ++p) *p = (char)toupper((unsigned char)*p);
    seg(o.r[0], C_WHITE, "%d", d.rssi);
    const char *al = dash_alias(d.mac);
    /* a drone's address (its Remote ID came from it): the drone's ID, the detail has the MAC */
    const DashDrone *dr = al[0] ? nullptr : dash_drone_by(d.mac);
    if (dr) al = dash_alias(dr->mac);
    seg(o.s, C_WHITE, "%s", al[0] ? al : dr && dr->id[0] ? dr->id : d.mac);
    bool own = !strcmp(d.node, self);
    seg(o.s2, C_DIM, "%s", own ? "THIS NODE" : dash_node_name(d.node));   /* whole, or not at all */
}

static void droneRow(const DashDrone &d, LvRow &o)
{
    uint32_t now = millis();
    bool live = now - d.last < 15000;
    char a[12];
    ago(a, sizeof(a), now - d.last);
    const char *al = dash_alias(d.mac);
    seg(o.l[0], live ? C_RED : C_DIM, "%s", al[0] ? al : d.id[0] ? d.id : d.mac);   /* red while up: no bar down the side */
    o.l[0].key = true;
    seg(o.r[0], rssiColor(d.rssi), "%d", d.rssi);
    seg(o.r[1], live ? C_WHITE : C_DIM, "%s", a);
    if (d.has & DASH_H_LOC)
        seg(o.s, C_WHITE, "%dM %.0fM/S %03.0f %s", (int)d.hagl ? (int)d.hagl : (int)d.alt, d.spd, d.hdg, ridStatus(d.status));
    else
        seg(o.s, C_DIM, "%s NO POSITION", uaType(d.uaType));
    if (d.plat || d.plon) {
        if (d.has & DASH_H_LOC) {
            double m = dash_dist_m(d.lat, d.lon, d.plat, d.plon);
            if (m < 1000) seg(o.s2, C_TITLE, "PILOT %dM", (int)m);
            else seg(o.s2, C_TITLE, "PILOT %.1fKM", m / 1000);
        } else seg(o.s2, C_TITLE, "PILOT");
    }
}

/* A mesh node: who, how loud, when last heard, what it does. */
static void nodeRow(const DashNode &n, LvRow &o)
{
    uint32_t now = millis();
    bool up = n.self || dash_node_up(n);
    char a[12];
    seg(o.l[0], n.self ? C_TITLE : up ? C_WHITE : C_DIM, "%s", n.self ? "THIS NODE" : dash_node_name(n.id));
    o.l[0].key = true;
    if (n.home) seg(o.l[1], C_CYAN, "HOME");
    if (!n.self) {
        if (n.heardMs) { ago(a, sizeof(a), now - n.heardMs); seg(o.r[1], up ? C_WHITE : C_DIM, "%s", up ? a : "OFFLINE"); }
        if (n.lrssi) seg(o.r[0], rssiColor(n.lrssi), "%d", n.lrssi);
    } else {
        seg(o.r[0], C_CYAN, "CH%u", rbmesh_channel());
    }
    seg(o.s, C_WHITE, "%s %s", n.id, dash_node_kind(n));
    if (n.dets) seg(o.s2, C_TITLE, "%lu HITS", (unsigned long)n.dets);
    else if (n.hasPos) seg(o.s2, C_ACCENT, "GPS %uSAT", n.sats);
}

static bool row(int f, int i, LvRow &o)
{
    memset(&o, 0, sizeof(o));
    RbLiveRow e;
    switch (f) {
    case FD_CAP:
    case FD_WD:
        if (!rb_live_get(f == FD_CAP ? RBL_MODE : RBL_WD, i, &e)) return false;
        capRow(e, f == FD_WD, o);
        return true;
    case FD_DET: {
        const DashDet *d = detAt(i, s_detWant);
        if (!d) return false;
        detRow(*d, o);
        return true;
    }
    case FD_DRONE:
        if (i >= s_ndrones) return false;
        droneRow(*s_drones[i], o);
        return true;
    case FD_MESH:
        if (i >= s_nnodes) return false;
        nodeRow(*s_nodes[i], o);
        return true;
    }
    return false;
}

/* Drones keep their place: the order they were first heard in. */
static void dronesRefresh(void)
{
    s_ndrones = dash_drones(s_drones);
    for (int i = 1; i < s_ndrones; ++i)
        for (int j = i; j > 0 && s_drones[j]->first > s_drones[j - 1]->first; --j) {
            DashDrone *t = s_drones[j];
            s_drones[j] = s_drones[j - 1];
            s_drones[j - 1] = t;
        }
}

/* --------------------------------------------------------------- draw */
static int listY(void) { return LIST_Y; }
/* This page's rows at its zoom (ui_zoom.h). */
static uz_rows_t rowsAt(void)
{
    int f = feed();
    return uz_rows(&s_zoom[f >= 0 ? f : 0], 2, ROW_H, 2, LIST_B - listY() + 1, false);
}
static int rowsOnScreen(void) { return rowsAt().rows; }

/* A row at the zoom m: text size m.s, a character's room (g) between parts. */
/* A part's text size: the row's, or a step smaller (never under 2) where at the row's it would
 * be cut: zoomed in, a long name steps down rather than lose its end. */
static int fitSize(const char *t, int s, int room)
{
    while (s > 2 && shell_text_w(t, s) > room) --s;
    return s;
}

/* t in at most max lines of w px at size 2, never cut: at its spaces and after a ':' '.' '-' '/'
 * '_' (ui_wrap), else split where a line is full. The line count, 0 when it needs more. */
static int lines2(const char *t, int w, char out[][UI_WRAP_LEN], int max)
{
    int n = ui_wrap(t, 2, w, out, max);
    if (n) return n;
    int per = (w + 2) / 8;
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    for (n = 0; *t; ++n) {
        if (n == max || per < 1) return 0;
        int len = (int)strlen(t), k = len < per ? len : per;
        memcpy(out[n], t, (size_t)k);
        out[n][k] = 0;
        t += k;
        while (*t == ' ') ++t;                   /* no line starts with a space */
    }
    return n;
}

static void drawRowAt(ui_canvas_t *c, int y, const LvRow &o, bool any, const uz_rows_t &m)
{
    const int s = m.s, g = 4 * s, y2 = y + uz_line_y(&m, 12, 1);
    uc_fill(c, 0, y, LCD_W, m.row_h, C_BLACK);
    if (!any) return;
    /* no box around a row: a hairline under it, so the text gets the room */
    uc_fill(c, LX0, y + m.row_h - 1, LX1 - LX0, 1, C_DARK);
    /* line 1: the right-hand parts, then the left ones whole if they all go in; else a part's
     * short form, then the line without its minor parts (the time, the radio), then both */
    int rw = 0;
    for (int k = 0; k < 2; ++k)
        if (o.r[k].t[0] && !(m.level && o.r[k].minor)) rw += shell_text_w(o.r[k].t, s) + g;
    int lroom = LX1 - LX0 - rw;
    bool drop = m.level > 0, alt = false;
    auto width = [&](bool dr, bool al) {
        int w = 0, n = 0;
        for (int k = 0; k < 3; ++k) {
            const Seg &p = o.l[k];
            if (!p.t[0] || (dr && p.minor)) continue;
            w += shell_text_w(al && p.alt[0] ? p.alt : p.t, s) + (n++ ? g : 0);
        }
        return w;
    };
    if (width(drop, false) > lroom) {
        if (width(drop, true) <= lroom) alt = true;
        else if (width(true, false) <= lroom) drop = true;
        else drop = alt = true;
    }
    /* the row's name, never left out: where it would not go in next to the numbers they go (the
     * detail has them); too long for the whole line at size 2, it takes both lines */
    const Seg *key = NULL;
    for (int k = 0; k < 3; ++k)
        if (o.l[k].key && o.l[k].t[0]) key = &o.l[k];
    const char *kt = key ? (alt && key->alt[0] ? key->alt : key->t) : NULL;
    bool rights = true;
    if (kt && shell_text_w(kt, 2) > lroom) {
        rights = false;
        lroom = LX1 - LX0;
    }
    if (kt && shell_text_w(kt, 2) > lroom) {
        char ln[2][UI_WRAP_LEN];
        int n = lines2(kt, lroom, ln, 2);
        for (int i = 0; i < n; ++i) uc_text(c, LX0, (i ? y2 : y + 1) + 5 * (s - 2), ln[i], 2, key->c);
        return;
    }
    int xr = LX1;
    for (int k = 0; rights && k < 2; ++k) {
        if (!o.r[k].t[0] || (m.level && o.r[k].minor)) continue;
        uc_text_r(c, xr, y + 1, o.r[k].t, s, o.r[k].c);
        xr -= shell_text_w(o.r[k].t, s) + g;
    }
    /* each part whole at the row's size, or a size smaller (never under 2), or not at all; the
     * ones before the name keep its room */
    const int kw = kt ? shell_text_w(kt, fitSize(kt, s, xr - LX0)) : 0;
    bool keyIn = false;
    int x = LX0;
    for (int k = 0; k < 3; ++k) {
        const Seg &p = o.l[k];
        if (!p.t[0] || (drop && p.minor)) continue;
        const char *t = alt && p.alt[0] ? p.alt : p.t;
        int room = xr - x - (key && !keyIn && &p != key ? kw + g : 0);
        int ss = fitSize(t, s, room);
        if (shell_text_w(t, ss) > room) continue;
        uc_text(c, x, y + 1 + 5 * (s - ss), t, ss, p.c);   /* a smaller one on the line's foot */
        x += shell_text_w(t, ss) + g;
        keyIn |= &p == key;
    }
    /* line 2: the right part (an SSID, a node) gets what the left leaves, or is left out whole;
     * a name stands in its address's place zoomed in, or where the two would not go in */
    bool nameOnly = o.s.minor && o.s.t[0] && o.s2.t[0];
    if (nameOnly && !m.level) {
        int s1 = fitSize(o.s.t, s, LX1 - LX0);
        nameOnly = shell_text_w(o.s.t, s1) + g + shell_text_w(o.s2.t, 2) > LX1 - LX0;
    }
    if (nameOnly) {
        int ss = fitSize(o.s2.t, s, LX1 - LX0);
        if (shell_text_w(o.s2.t, ss) <= LX1 - LX0) uc_text(c, LX0, y2 + 5 * (s - ss), o.s2.t, ss, o.s2.c);
        return;
    }
    int lw = 0;
    if (o.s.t[0]) {
        int s1 = fitSize(o.s.t, s, LX1 - LX0);
        if (shell_text_w(o.s.t, s1) <= LX1 - LX0) {
            uc_text(c, LX0, y2 + 5 * (s - s1), o.s.t, s1, o.s.c);
            lw = shell_text_w(o.s.t, s1);
        }
    }
    if (o.s2.t[0]) {
        int x2 = LX0 + lw + (lw ? g : 0);
        int room = LX1 - x2;
        int ss = fitSize(o.s2.t, s, room);
        if (shell_text_w(o.s2.t, ss) <= room) uc_text_r(c, LX1, y2 + 5 * (s - ss), o.s2.t, ss, o.s2.c);   /* right-aligned */
    }
}

static void headerText(char *right, size_t n, uint16_t *col)
{
    int f = feed();
    *col = C_ACCENT;
    if (s_top > 0 && s_newSince > 0) { snprintf(right, n, "+%d HELD", s_newSince); *col = C_YELLOW; return; }
    if (s_top > 0) { snprintf(right, n, "HELD"); *col = C_YELLOW; return; }
    switch (f) {
    case FD_CAP: snprintf(right, n, "%lu/S", (unsigned long)rb_live_rate(RBL_MODE)); break;
    case FD_WD:
        snprintf(right, n, "%lu SEEN", (unsigned long)(wdWifiCount() + wdBleCount() + wdZbCount()));
        if (!wdOn()) { snprintf(right, n, "OFF"); *col = C_DIM; }
        break;
    case FD_DET: snprintf(right, n, "%d", detCount(s_detWant)); *col = C_ACCENT; break;
    case FD_DRONE: snprintf(right, n, "%d LIVE", dash_drones_live()); *col = dash_drones_live() ? C_RED : C_CYAN; break;
    case FD_MESH: {
        int up = 0;
        for (int i = 0; i < s_nnodes; ++i) if (!s_nodes[i]->self && dash_node_up(*s_nodes[i])) ++up;
        snprintf(right, n, "%s %d UP", rbmesh_state_word(), up);
        *col = rbmesh_state() == RBM_UP ? C_ACCENT : C_DIM;
        break;
    }
    default: right[0] = 0;
    }
}

static const char *pageName(int f)
{
    switch (f) {
    case FD_WD: return "WARDRIVE";
    case FD_DET: return "DETECTIONS";
    case FD_DRONE: return "DRONES";
    case FD_MESH: return "NODES";
    default: return "LIVE";
    }
}

/* DETECTOR's own list: MENU in its header and its watch list while it has caught nothing
 * (det_menu.h). FLOCK-YOU and AXEOFF list detections too, but watch for what they are. */
static bool detHere(void) { return feed() == FD_DET && !strcmp(s_id, "detector"); }

static void drawHeader(ui_canvas_t *c, bool force)
{
    char right[24];
    uint16_t col;
    headerText(right, sizeof(right), &col);
    const char *pg = s_detail ? "DETAIL" : pageName(feed());
    /* a word to tap on the right: DETECTOR's MENU (the count before it), a detection's NAME,
     * SKY SPY's MAP (its drones on the map, skyspy_map.h) */
    const char *act = feed() == FD_DRONE ? "MAP" : s_detail ? (feed() == FD_DET ? "NAME" : NULL) : detHere() ? "MENU" : NULL;
    uint32_t h = fnv(fnv(fnv(2166136261u, right, strlen(right)), &col, 2), pg, strlen(pg));
    h = fnv(h, &s_page, sizeof(s_page));
    if (act) h = fnv(h, act, strlen(act));
    if (!force && h == s_hdrHash) return;
    s_hdrHash = h;
    if (act) {
        ui_header(c, s_title, pg, NULL, 0);
        uc_text_r(c, LCD_W - UI_SAFE_X, 4, act, 2, C_CYAN);
        if (!s_detail && right[0] && strcmp(right, "0"))      /* none yet: the screen says so */
            uc_text_r(c, LCD_W - UI_SAFE_X - shell_text_w(act, 2) - 14, 4, right, 2, col);
    } else {
        ui_header(c, s_title, pg, right, col);
    }
    ui_push(0, 0, LCD_W, UI_HDR_H);            /* which page: the bar's dots (drawAll) */
}

/* Nothing in the list yet: the screen still shows what the module sees.
 * A grid of live readings, three across, each a rounded block (a dim label
 * over the value in its colour), redrawn only when one of them changes. */
struct Cell { char k[14]; char v[20]; uint16_t c; };
#define CELLS_MAX 9
#define CELL_H    40
#define CELL_GAP  3
#define CELL_W    ((LCD_W - 8 - 2 * CELL_GAP) / 3)

static void cell(Cell *cs, int &n, const char *k, uint16_t c, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
static void cell(Cell *cs, int &n, const char *k, uint16_t c, const char *fmt, ...)
{
    if (n >= CELLS_MAX) return;
    Cell &e = cs[n++];
    strlcpy(e.k, k, sizeof(e.k));
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e.v, sizeof(e.v), fmt, ap);
    va_end(ap);
    e.c = c;
}

static void kb(char *o, size_t n, uint32_t b)
{
    if (b >= 1048576) snprintf(o, n, "%.1fM", b / 1048576.0);
    else snprintf(o, n, "%luK", (unsigned long)(b / 1024));
}

static void cellC5(Cell *cs, int &n)
{
    char v[16];
    uint16_t c = C_DIM;
    coscan_summary(v, sizeof(v), &c);
    cell(cs, n, "C5 RADIO", c == C_DIM ? C_RED : C_ACCENT, "%s", v);
}

static void cellGps(Cell *cs, int &n)
{
    double la, lo;
    float acc;
    if (wdGpsFix(la, lo, acc)) cell(cs, n, "GPS", C_ACCENT, "%dM FIX", (int)acc);
    else cell(cs, n, "GPS", C_DIM, "NO FIX");
}

static void cellMesh(Cell *cs, int &n, const RbMeshStats &m)
{
    if (rbmesh_state() != RBM_UP) cell(cs, n, "MESH", C_DIM, "%s", rbmesh_state_word());
    else cell(cs, n, "MESH PEERS", m.peers ? C_ACCENT : C_DIM, "%u", m.peers);
}

static int panelCells(int f, Cell *cs)
{
    int n = 0;
    RbMeshStats m;
    memset(&m, 0, sizeof(m));
    rbmesh_stats(m);
    switch (f) {
    case FD_CAP: {
        int which = !strcmp(s_id, "blesniff") ? 1 : 0;
        RbCapStatus st;
        memset(&st, 0, sizeof(st));
        bool ok = cap_status(which, &st);
        const char *state = ok && st.state ? st.state : "idle";
        uint16_t sc = !strcmp(state, "recording") ? C_ACCENT : !strcmp(state, "paused") ? C_TITLE : C_DIM;
        char up[16];
        snprintf(up, sizeof(up), "%s", state);
        for (char *q = up; *q; ++q) *q = toupper(*q);
        cell(cs, n, "STATE", sc, "%s", up);
        cell(cs, n, which ? "ADVERTS" : "FRAMES", C_CYAN, "%lu", (unsigned long)st.total);
        cell(cs, n, "RATE", st.pps ? C_ACCENT : C_DIM, "%lu/S", (unsigned long)st.pps);
        cell(cs, n, "DROPPED", st.dropped ? C_RED : C_ACCENT, "%lu", (unsigned long)st.dropped);
        char b1[10], b2[10];
        kb(b1, sizeof(b1), st.bytes + st.bytes2);
        kb(b2, sizeof(b2), st.cap);
        cell(cs, n, "BUFFER", C_CYAN, "%s/%s", b1, b2);
        if (!which) {
            if (st.chan) cell(cs, n, "CHANNEL", C_ACCENT, "%s%d", st.chan > 14 ? "5G " : "", st.chan);
            else cell(cs, n, "CHANNEL", C_ACCENT, "HOPPING");
        } else {
            cell(cs, n, "LIVE ROWS", C_ACCENT, "%d", rb_live_count(RBL_MODE));
        }
        cellC5(cs, n);
        cellMesh(cs, n, m);
        break;
    }
    case FD_DRONE:
        cell(cs, n, "DRONES", m.drones ? C_RED : C_CYAN, "%lu", (unsigned long)m.drones);
        cell(cs, n, "LIVE NOW", dash_drones_live() ? C_RED : C_CYAN, "%d", dash_drones_live());
        cellC5(cs, n);
        cellGps(cs, n);
        cellMesh(cs, n, m);
        cell(cs, n, "MESH RX", C_CYAN, "%lu", (unsigned long)m.rx);
        break;
    case FD_WD: {
        cell(cs, n, "WIFI", C_ACCENT, "%lu", (unsigned long)wdWifiCount());
        cell(cs, n, "BLE", C_ACCENT, "%lu", (unsigned long)wdBleCount());
        cell(cs, n, "ZIGBEE", C_ACCENT, "%lu", (unsigned long)wdZbCount());
        cell(cs, n, "WARDRIVE", wdOn() ? C_ACCENT : C_DIM, "%s", wdOn() ? "ON" : "OFF");
        char ch[14];
        wdChannelsText(ch, sizeof(ch));
        cell(cs, n, "CHANNELS", C_ACCENT, "%s", ch);
        cellGps(cs, n);
        cellC5(cs, n);
        break;
    }
    case FD_MESH: {
        cell(cs, n, "STATE", rbmesh_state() == RBM_UP ? C_ACCENT : C_DIM, "%s", rbmesh_state_word());
        cell(cs, n, "CHANNEL", C_ACCENT, "%u", rbmesh_channel());
        cell(cs, n, "PEERS", m.peers ? C_ACCENT : C_DIM, "%u", m.peers);
        cell(cs, n, "ROLE", C_CYAN, "%s", rbmesh_home() ? "HOME" : "REMOTE");
        cell(cs, n, "RX", C_CYAN, "%lu", (unsigned long)m.rx);
        cell(cs, n, "TX", m.txFail ? C_RED : C_ACCENT, "%lu", (unsigned long)m.tx);
        cell(cs, n, "ENCRYPTED", m.enc ? C_ACCENT : C_RED, "%s", m.enc ? "YES" : "NO");
        cellC5(cs, n);
        break;
    }
    }
    return n;
}

static void drawPanel(ui_canvas_t *c, bool force, int y0)
{
    Cell cs[CELLS_MAX];
    memset(cs, 0, sizeof(cs));
    int n = panelCells(feed(), cs);
    int rows = (LIST_B + 1 - y0 + CELL_GAP) / (CELL_H + CELL_GAP);
    if (n > rows * 3) n = rows * 3;
    uint32_t h = fnv(fnv(fnv(2166136261u, cs, sizeof(cs)), &n, sizeof(n)), &y0, sizeof(y0)) | 4;
    if (!force && h == s_pHash) return;
    s_pHash = h;
    uc_fill(c, 0, y0 - 2, LCD_W, LIST_B - y0 + 3, C_BLACK);
    for (int i = 0; i < n; ++i) {
        int x = 4 + (i % 3) * (CELL_W + CELL_GAP), y = y0 + (i / 3) * (CELL_H + CELL_GAP);
        ui_block(c, x, y, CELL_W, CELL_H, UI_NORMAL);
        /* the value whole: size 3 where it goes in, else 2, else two lines of 2 under a higher label */
        char ln[2][UI_WRAP_LEN];
        int vs = shell_text_w(cs[i].v, 3) <= CELL_W - 8 ? 3 : 2;
        int nl = shell_text_w(cs[i].v, 2) <= CELL_W - 8 ? 1 : lines2(cs[i].v, CELL_W - 8, ln, 2);
        if (nl == 1) {
            uc_text_c(c, x, CELL_W, y + 5, cs[i].k, 2, C_DIM);
            uc_text_c(c, x, CELL_W, y + 17 + (CELL_H - 20 - 5 * vs) / 2, cs[i].v, vs, cs[i].c);
        } else {
            uc_text_c(c, x, CELL_W, y + 3, cs[i].k, 2, C_DIM);
            for (int j = 0; j < nl; ++j) uc_text_c(c, x, CELL_W, y + 15 + 12 * j, ln[j], 2, cs[i].c);
        }
    }
    ui_push(0, y0 - 2, LCD_W, LIST_B - y0 + 3);
}

/* DETECTOR with nothing caught yet: what it watches for, by name, in a block that opens its
 * menu (a tap anywhere under the header). Every name whole: a line takes the names that fit,
 * the rest go on the next one. Nothing on: it says so and how to pick. */
#define W_GAP 24                         /* " / " between two names */
static void drawWatching(ui_canvas_t *c, bool force, int y0)
{
    const char *names[12];
    int oth = 0, n = det_watch_names(names, 10, &oth);
    char more[28] = "";
    if (oth > 0) snprintf(more, sizeof(more), "+%d OTHER FILTER%s", oth, oth == 1 ? "" : "S");
    if (more[0]) names[n++] = more;
    uint16_t ac = C_ACCENT, tc = C_TITLE;          /* a theme switch draws it again */
    uint32_t h = fnv(fnv(fnv(fnv(7, &n, sizeof(n)), &ac, 2), &tc, 2), &y0, sizeof(y0));
    for (int i = 0; i < n; ++i) h = fnv(h, names[i], strlen(names[i]) + 1);
    if (!force && h == s_pHash) return;
    s_pHash = h;
    uc_fill(c, 0, y0 - 2, LCD_W, LIST_B - y0 + 3, C_BLACK);
    uc_text_c(c, 0, LCD_W, y0 + 4, "NO DETECTIONS YET", 2, tc);
    const int bx = 4, by = y0 + 20, bw = LCD_W - 8, bh = UI_BODY_H - by;   /* to the bar */
    ui_button_block(c, bx, by, bw, bh, UI_NORMAL);
    if (!n) {
        uc_text_c(c, bx, bw, by + bh / 2 - 16, "NOT WATCHING FOR ANYTHING", 2, tc);
        uc_text_c(c, bx, bw, by + bh / 2 + 6, "TAP TO PICK WHAT TO DETECT", 2, ac);
    } else {
        /* the lines: names[ends[i-1] .. ends[i]) each, centred; WATCHING FOR over them, the two
         * centred together above TAP TO CHANGE */
        const int iw = LX1 - LX0;
        int ends[8], widths[8], nl = 0;
        for (int first = 0; first < n && nl < 6;) {
            int end = first, w = 0;
            while (end < n) {
                int nw = shell_text_w(names[end], 2) + (end > first ? W_GAP : 0);
                if (end > first && w + nw > iw) break;
                w += nw;
                ++end;
            }
            ends[nl] = end;
            widths[nl++] = w;
            first = end;
        }
        const int top = by + 6, bot = by + bh - 24, gh = 10 + 8 + nl * 14 - 4;
        int ly = top + (bot - top - gh) / 2;
        uc_text_c(c, bx, bw, ly, "WATCHING FOR", 2, tc);
        ly += 18;
        for (int l = 0, first = 0; l < nl; ++l, ly += 14) {
            int x = LCD_W / 2 - widths[l] / 2;
            for (int i = first; i < ends[l]; ++i) {
                if (i > first) {
                    uc_text(c, x + 8, ly, "/", 2, C_DIM);
                    x += W_GAP;
                }
                uc_text(c, x, ly, names[i], 2, names[i] == more ? C_WHITE : ac);
                x += shell_text_w(names[i], 2);
            }
            first = ends[l];
        }
        uc_text_c(c, bx, bw, by + bh - 19, "TAP TO CHANGE", 2, C_DIM);
    }
    ui_push(0, y0 - 2, LCD_W, LIST_B - y0 + 3);
}

/* A list of detections with none yet (FLOCK, AXEOFF; DETECTOR above): it says so, and where
 * it is watching, in the theme's colours; the screen is detections only, no numbers in their
 * place. */
static void drawNoDet(ui_canvas_t *c, bool force, int y0)
{
    if (detHere()) {
        drawWatching(c, force, y0);
        return;
    }
    char l2[34];
    snprintf(l2, sizeof(l2), "WATCHING HERE AND ON THE MESH");
    uint16_t ac = C_ACCENT, tc = C_TITLE;          /* a theme switch draws it again */
    uint32_t h = fnv(fnv(fnv(fnv(5, l2, strlen(l2)), &ac, 2), &tc, 2), &y0, sizeof(y0));
    if (!force && h == s_pHash) return;
    s_pHash = h;
    uc_fill(c, 0, y0 - 2, LCD_W, LIST_B - y0 + 3, C_BLACK);
    int mid = (y0 + LIST_B) / 2;
    uc_text_c(c, 0, LCD_W, mid - 14, "NO DETECTIONS YET", 2, tc);
    uc_text_c(c, 0, LCD_W, mid + 6, l2, 2, ac);
    ui_push(0, y0 - 2, LCD_W, LIST_B - y0 + 3);
}

static void drawList(bool force)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    int f = feed();
    int n = count(f);
    const uz_rows_t m = rowsAt();
    const int rows = m.rows, rh = m.row_h;
    if (s_top > n - 1) s_top = n > 0 ? n - 1 : 0;
    if (!n) {
        if (s_hash[1] != 1) force = true;       /* coming from rows: everything under the header */
        if (f == FD_DET) drawNoDet(c, force, listY());
        else drawPanel(c, force, listY());
        for (int k = 1; k <= ROWS_MAX; ++k) s_hash[k] = 1;
        drawHeader(c, force);
        return;
    }
    if (s_hash[1] == 1) force = true;           /* coming from the panel */
    int y0 = listY();
    for (int k = 0; k < rows; ++k) {
        LvRow o;
        bool any = row(f, s_top + k, o);
        uint32_t h = any ? fnv(2166136261u, &o, sizeof(o)) : 2;
        if (!force && h == s_hash[k]) continue;
        s_hash[k] = h;
        drawRowAt(c, y0 + k * rh, o, any, m);
        ui_push(0, y0 + k * rh, LCD_W, rh);
    }
    /* below the last whole row: black */
    int yb = y0 + rows * rh;
    if (force && yb <= LIST_B) {
        uc_fill(c, 0, yb, LCD_W, UI_BODY_H - yb, C_BLACK);
        ui_push(0, yb, LCD_W, UI_BODY_H - yb);
    }
    /* a short list: the readings under it, in the room it leaves (not under detections: that
     * screen is the detections and nothing else) */
    if (f != FD_DET && s_top == 0 && n < rows && LIST_B - (y0 + n * rh) + 1 >= CELL_H) {
        drawPanel(c, force, y0 + n * rh + 2);
    } else {
        s_pHash = 0;                            /* the list fills the screen: no panel */
    }
    /* where in the list: a thin bar on the right edge (drawn, never a hit zone) */
    if (n > rows) {
        int bh = LIST_B - y0, th = bh * rows / n;
        if (th < 6) th = 6;
        int ty = y0 + (bh - th) * s_top / (n - rows > 0 ? n - rows : 1);
        if (ty > y0 + bh - th) ty = y0 + bh - th;
        uint32_t h = fnv(fnv(3, &ty, 4), &th, 4);
        if (force || h != s_hash[ROWS_MAX]) {
            s_hash[ROWS_MAX] = h;
            /* redraw the right edge of the rows under it: they were drawn above */
            uc_fill(c, LCD_W - 3, y0, 2, bh, C_BLACK);
            uc_fill(c, LCD_W - 3, ty, 2, th, s_top ? C_YELLOW : C_DARK);
            ui_push(LCD_W - 3, y0, 2, bh);
        }
    }
    drawHeader(c, force);
}

/* ------------------------------------------------------------- detail */
static int s_dl;
static ui_canvas_t *s_dc;
static int s_dy0, s_dy1;
static void dline(const char *label, uint16_t vc, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void dline(const char *label, uint16_t vc, const char *fmt, ...)
{
    char v[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(v, sizeof(v), fmt, ap);
    va_end(ap);
    /* a value longer than its room goes on in the lines under it, never cut (a filter's whole
     * description): at its spaces and marks, else where a line is full */
    const int room = LX1 - LX0 - 80;
    char lines[4][UI_WRAP_LEN];
    int nl = shell_text_w(v, 2) > room ? lines2(v, room, lines, 4) : 0;
    for (int i = 0; i < (nl ? nl : 1); ++i) {
        int k = s_dl++ - s_dTop;
        int y = s_dy0 + k * DL_DY;
        if (k < 0 || y + 10 > s_dy1) continue;
        if (!i) uc_text(s_dc, LX0, y, label, 2, C_DIM);
        uc_text(s_dc, LX0 + 80, y, nl ? lines[i] : v, 2, vc);
    }
}

static void rawLines(const uint8_t *b, int n, int len)
{
    for (int o = 0; o < n; o += 8) {
        char h[32];
        int p = 0;
        for (int i = o; i < n && i < o + 8; ++i) p += snprintf(h + p, sizeof(h) - p, "%02X ", b[i]);
        if (p) h[p - 1] = 0;
        char lb[8];
        snprintf(lb, sizeof(lb), "%03d", o);
        dline(o ? lb : "BYTES", C_DIM, "%s", h);
    }
    if (n < len) dline("", C_DIM, "FIRST %d OF %d BYTES", n, len);   /* the ring keeps a frame's start */
}

static void nodeDetail(void);
static void detailBody(void)
{
    char t[16], a[12];
    int f = feed();
    uint32_t now = millis();
    if (f == FD_CAP || f == FD_WD) {
        const RbLiveRow &e = *s_dRow;
        hms(t, sizeof(t), e.ms);
        ago(a, sizeof(a), now - e.ms);
        dline("TIME", C_WHITE, "%s  %s AGO", t, a);
        if (e.idx) dline("FRAME", C_WHITE, "#%lu", (unsigned long)e.idx);
        if (e.kind == RBL_K_WIFI)
            dline("RADIO", C_ACCENT, "WI-FI %s CH %u", e.ch > 14 ? "5 GHZ" : "2.4 GHZ", e.ch);
        else if (e.kind == RBL_K_BLE) dline("RADIO", C_ACCENT, "BLE%s", e.ch ? "" : " (37-39)");
        else dline("RADIO", C_ACCENT, "802.15.4 CH %u", e.ch);
        dline("TYPE", C_CYAN, "%s%s%s%s", e.type, e.flags & RBL_F_NEW ? " NEW" : "", e.flags & RBL_F_RETRY ? " RETRY" : "",
              e.flags & RBL_F_PROT ? " PROTECTED" : "");
        dline("RSSI", rssiColor(e.rssi), "%d DBM", e.rssi);
        if (e.len) dline("LENGTH", C_WHITE, "%u BYTES", e.len);
        if (e.src[0]) dline(e.kind == RBL_K_BLE ? "ADDRESS" : "SOURCE", C_WHITE, "%s", e.src);
        if (e.kind == RBL_K_BLE) {
            static const char *k[] = { "PUBLIC", "RANDOM STATIC", "RANDOM NRPA", "RANDOM RPA" };
            if (!(f == FD_WD)) dline("ADDR", C_WHITE, "%s", k[e.atype & 3]);
            if (e.txp != -128) dline("TX POWER", C_WHITE, "%d DBM", e.txp);
            if (e.pan) {
                const char *co = company(e.pan);
                dline("COMPANY", C_WHITE, "%04X %s", e.pan, co ? co : "");
            }
        }
        if (e.dst[0]) dline("DEST", C_WHITE, "%s", isBcast(e.dst) ? "BROADCAST" : e.dst);
        if (e.bssid[0]) dline("BSSID", C_WHITE, "%s", e.bssid);
        if (e.kind == RBL_K_154 && e.pan != 0xFFFF) dline("PAN", C_WHITE, "%04X", e.pan);
        if (e.name[0]) dline(e.kind == RBL_K_WIFI ? "SSID" : "NAME", C_TITLE, "%s", e.name);
        if (e.nraw) rawLines(e.raw, e.nraw, e.len);
        return;
    }
    if (f == FD_DET) {
        const DashDet &d = s_dDet;
        hms(t, sizeof(t), d.ms);
        ago(a, sizeof(a), now - d.ms);
        dline("TIME", C_WHITE, "%s  %s AGO", t, a);
        dline("MAC", C_WHITE, "%s", d.mac);
        const char *al = dash_alias(d.mac);
        if (al[0]) dline("ALIAS", C_ACCENT, "%s", al);
        const DashDrone *dr = dash_drone_by(d.mac);
        if (dr) {   /* the address a drone's Remote ID came from: this is that drone */
            const char *da = dash_alias(dr->mac);
            dline("DRONE", C_TITLE, "%s%s%s", dr->id[0] ? dr->id : dr->mac, da[0] ? "  " : "", da);
        }
        char desc[sizeof(d.desc)];
        strlcpy(desc, d.desc[0] ? d.desc : "-", sizeof(desc));
        for (char *p = desc; *p; ++p) *p = (char)toupper((unsigned char)*p);   /* the screen's capitals */
        dline("FILTER", C_TITLE, "%s", desc);
        dline("TYPE", C_WHITE, "%s  %s  %s", dash_type_code(d.type), d.wifi ? "WI-FI" : "BLE", d.isNew ? "NEW" : "UPDATE");
        dline("RSSI", C_WHITE, "%d DBM", d.rssi);
        dline("NODE", C_WHITE, "%s %s", dash_node_name(d.node), d.node);
        const DashDev *v = dash_dev(d.mac);
        if (v) {
            if (v->match[0]) dline("MATCH", C_WHITE, "%s", v->match);
            ago(a, sizeof(a), now - v->first);
            char b[12];
            ago(b, sizeof(b), now - v->last);
            dline("SEEN", C_WHITE, "%lu HITS  FIRST %s  LAST %s", (unsigned long)v->hits, a, b);
            for (int i = 0; i < v->nseen; ++i) {
                ago(a, sizeof(a), now - v->seen[i].ms);
                dline(i ? "" : "HEARD BY", rssiColor(v->seen[i].rssi), "%s %d DBM %s", dash_node_name(v->seen[i].node),
                      v->seen[i].rssi, a);
            }
        }
        return;
    }
    if (f == FD_DRONE) {
        const DashDrone *d = dash_drone_by(s_dKey);
        if (!d) { dline("DRONE", C_DIM, "%s GONE", s_dKey); return; }
        ago(a, sizeof(a), now - d->last);
        dline("ID", C_TITLE, "%s", d->id[0] ? d->id : "NO ID");
        const char *al = dash_alias(d->mac);
        if (al[0]) dline("ALIAS", C_CYAN, "%s", al);
        static const char *src[] = { "WI-FI BEACON", "WI-FI NAN", "BLE" };
        dline("MAC", C_WHITE, "%s  %s", d->mac, d->own < 3 ? src[d->own] : "?");
        /* the same drone on its other radios: the same ID from another address */
        for (int i = 0; i < d->links.n; ++i)
            dline(i ? "" : "ALSO AS", C_WHITE, "%s  %s", d->links.mac[i], d->links.src[i] < 3 ? src[d->links.src[i]] : "?");
        dline("TYPE", C_WHITE, "%s", uaType(d->uaType));
        dline("STATUS", d->status == 3 ? C_RED : C_WHITE, "%s", ridStatus(d->status));
        if (d->op[0]) dline("OPERATOR", C_WHITE, "%s", d->op);
        if (d->desc[0]) dline("DESC", C_WHITE, "%s", d->desc);
        if (d->has & DASH_H_LOC) {
            dline("LAT", C_WHITE, "%.6f", d->lat);
            dline("LON", C_WHITE, "%.6f", d->lon);
            dline("ALT", C_WHITE, "%dM MSL  %dM AGL", (int)d->alt, (int)d->hagl);
            dline("SPEED", C_WHITE, "%.1fM/S  VERT %+.1fM/S", d->spd, d->vspd);
            dline("HEADING", C_WHITE, "%03.0f", d->hdg);
        } else {
            dline("POSITION", C_DIM, "NONE YET");
        }
        if (d->plat || d->plon) {
            dline("PILOT", C_TITLE, "%.6f %.6f", d->plat, d->plon);
            if (d->has & DASH_H_LOC) dline("PILOT", C_TITLE, "%dM AWAY", (int)dash_dist_m(d->lat, d->lon, d->plat, d->plon));
        }
        dline("RSSI", rssiColor(d->rssi), "%d DBM  %s", d->rssi, d->src < 3 ? src[d->src] : "?");
        dline("HEARD", C_WHITE, "%s  %s AGO", dash_node_name(d->node), a);
        ago(a, sizeof(a), now - d->first);
        dline("REPORTS", C_WHITE, "%lu  FIRST %s AGO", (unsigned long)d->reports, a);
        return;
    }
    if (f == FD_MESH) { nodeDetail(); return; }
}

static void nodeDetail(void)
{
    const DashNode *n = dash_node(s_dKey);
    char a[12];
    uint32_t now = millis();
    if (!n) { dline("NODE", C_RED, "%s GONE", s_dKey); return; }
    bool up = n->self || dash_node_up(*n);
    dline("NODE", C_TITLE, "%s  %s", dash_node_name(n->id), n->id);
    dline("KIND", C_CYAN, "%s%s", dash_node_kind(*n), n->home ? "  HOME" : "");
    if (!n->self) {
        if (n->heardMs) { ago(a, sizeof(a), now - n->heardMs); dline("HEARD", up ? C_WHITE : C_RED, "%s AGO%s", a, up ? "" : "  OFFLINE"); }
        if (n->lrssi) dline("RSSI", rssiColor(n->lrssi), "%d DBM", n->lrssi);
    }
    if (n->hasStatus) {
        dline("UPTIME", C_WHITE, "%luH %02luM", (unsigned long)(n->up / 3600), (unsigned long)(n->up / 60 % 60));
        dline("HEAP", C_WHITE, "%luK", (unsigned long)(n->heap / 1024));
        dline("CHANNEL", C_ACCENT, "%u  %u PEERS", n->ch, n->peers);
        if (n->fw[0]) dline("FIRMWARE", C_WHITE, "%s", n->fw);
        dline("KEYED", n->keyed ? C_ACCENT : C_RED, "%s", n->keyed ? "YES" : "NO");
    }
    dline("HITS", n->dets ? C_TITLE : C_WHITE, "%lu", (unsigned long)n->dets);
    if (n->hasPos) {
        ago(a, sizeof(a), now - n->posMs);
        dline("POSITION", C_WHITE, "%.5f %.5f", n->lat, n->lon);
        dline("GPS", C_WHITE, "%dM  %u SATS  %s AGO", (int)n->acc, n->sats, a);
    }
}

static void drawDetail(bool force)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    s_dc = c;
    s_dy0 = LIST_Y + 2;
    s_dy1 = LIST_B;
    /* build into the canvas, then compare: the detail is small, sent whole only when it changed */
    uc_fill(c, 0, LIST_Y, LCD_W, UI_BODY_H - LIST_Y, C_BLACK);
    s_dl = 0;
    detailBody();
    s_dLines = s_dl;
    /* more lines than the space above the bar holds: the list's thin bar on the right edge says
     * there are more and where these are (a drag or USR1 for the rest) */
    int per = (s_dy1 - s_dy0) / DL_DY;
    if (s_dLines > per) {
        int bh = s_dy1 - s_dy0, th = bh * per / s_dLines;
        if (th < 6) th = 6;
        int ty = s_dy0 + (bh - th) * s_dTop / (s_dLines - per);
        if (ty > s_dy0 + bh - th) ty = s_dy0 + bh - th;
        uc_fill(c, LCD_W - 3, ty, 2, th, C_DARK);
    }
    uint32_t h = 2166136261u;
    for (int y = LIST_Y; y < UI_BODY_H; y += 3) h = fnv(h, c->px + y * LCD_W, LCD_W * 2);
    if (force || h != s_hash[0]) {
        s_hash[0] = h;
        ui_push(0, LIST_Y, LCD_W, UI_BODY_H - LIST_Y);
    }
    drawHeader(c, force);
}

static void drawAll(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_bar_dots(s_detail || s_npages < 2 ? 0 : s_npages, s_page);   /* which page: the bar's dots */
    ui_push_all();
    for (int k = 0; k <= ROWS_MAX; ++k) s_hash[k] = 0;
    s_hdrHash = s_pHash = 0;
    if (s_detail) drawDetail(true);
    else drawList(true);
    shell_drag_area(0, s_detail ? LIST_Y : listY(), LCD_W, (s_detail ? s_dy1 : LIST_B) - (s_detail ? LIST_Y : listY()));
}

/* ------------------------------------------------------------- update */
/* Rows that came in since the last look: while scrolled, the view moves
 * down with them so it holds still. */
static void follow(void)
{
    int f = feed();
    if (f == FD_CAP || f == FD_WD) {
        uint32_t q = rb_live_seq(f == FD_CAP ? RBL_MODE : RBL_WD);
        uint32_t d = q - s_seq;
        s_seq = q;
        if (s_top > 0 && d) {
            s_top += (int)d;
            s_dragTop += (int)d;
            s_newSince += (int)d;
        }
        int n = count(f);
        if (s_top > 0 && s_top >= n) s_top = n > 0 ? n - 1 : 0;   /* fell off the end of the ring */
        return;
    }
    if (f == FD_DET) {
        if (s_top > 0 && s_anchorMs) {
            int n = dash_det_count();
            for (int i = 0, j = 0; i < n; ++i) {          /* j: its place in this list */
                const DashDet *d = dash_det_at(i);
                if (!d || !detKeeps(s_detWant, *d)) continue;
                if (d->ms == s_anchorMs && !strcmp(d->mac, s_anchorMac)) {
                    if (j != s_top) {
                        s_newSince += j - s_top;
                        s_dragTop += j - s_top;
                        s_top = j;
                    }
                    break;
                }
                ++j;
            }
        }
        const DashDet *d = detAt(s_top, s_detWant);
        s_anchorMs = d ? d->ms : 0;
        strlcpy(s_anchorMac, d ? d->mac : "", sizeof(s_anchorMac));
    }
}

static void setTop(int t)
{
    int n = count(feed());
    int rows = rowsOnScreen();
    int maxTop = n - rows > 0 ? n - rows : 0;
    if (t > maxTop) t = maxTop;
    if (t < 0) t = 0;
    if (t == 0) s_newSince = 0;
    s_top = t;
    const DashDet *d = feed() == FD_DET ? detAt(s_top, s_detWant) : NULL;
    s_anchorMs = d ? d->ms : 0;
    strlcpy(s_anchorMac, d ? d->mac : "", sizeof(s_anchorMac));
}

static void buildPages(void)
{
    int f = feedFor(s_id);
    s_npages = 0;
    if (f >= 0) s_pages[s_npages++] = f;
    else if (wdOn()) s_pages[s_npages++] = FD_WD;   /* a mode with no list of its own: the wardrive's */
    if (s_page >= s_npages) s_page = 0;
}

/* ------------------------------------------------------------ the API */
bool blue_live_has(const char *id)
{
    int f = feedFor(id);
    return f >= 0 && (f != FD_WD || wdOn());
}

void blue_live_open(const char *id, const char *title, void (*back)(void))
{
    strlcpy(s_id, id, sizeof(s_id));
    s_detWant = detWantFor(s_id);
    s_title = title;
    s_back = back;
    s_page = 0;
    buildPages();
    s_active = true;
    s_detail = false;
    s_top = s_newSince = 0;
    s_dragging = false;
    s_seq = rb_live_seq(feed() == FD_WD ? RBL_WD : RBL_MODE);
    if (feed() == FD_DRONE) dronesRefresh();
    if (feed() == FD_MESH) nodesRefresh();
    drawAll();
    s_lastMs = s_lastFull = millis();
}

bool blue_live_active(void) { return s_active; }
void blue_live_redraw(void)
{
    if (s_active && skyspy_map_active()) skyspy_map_redraw();
    else if (s_active) drawAll();
}

void blue_live_close(void)
{
    if (!s_active) return;
    if (ui_kb_active()) ui_kb_abort();
    skyspy_map_close();
    det_menu_close();
    s_active = false;
    s_detail = false;
    shell_drag_area(0, 0, 0, 0);
    heap_caps_free(s_dRow);
    s_dRow = NULL;
}

static void leave(void)
{
    blue_live_close();
    if (s_back) s_back();
}

static void closeDetail(void)
{
    s_detail = false;
    drawAll();
}

/* DETECTOR's menu over the list (det_menu.h): back, the list as it is now. */
static void menuBack(void) { blue_live_redraw(); }
static void openMenu(void)
{
    s_dragging = false;
    shell_beep(1600, 20);
    det_menu_open(menuBack);
}

/* NAME on a detection's detail: its alias, as the phone names it (the console's alias verb:
 * this Recon's lists and the mesh's). */
static void nameDone(const char *text, bool ok)
{
    if (ok && s_dDet.mac[0]) {
        char line[96];
        snprintf(line, sizeof(line), "alias %s %s", s_dDet.mac, text[0] ? text : "-");
        rbmesh_console_line(line);
        shell_toast(text[0] ? "NAMED" : "NAME CLEARED", C_ACCENT, 1200);
    }
    drawAll();
}
static void openName(void)
{
    s_dragging = false;
    shell_drag_area(0, 0, 0, 0);             /* the keyboard's taps: no list under it */
    ui_kb_open("NAME THIS DEVICE", dash_alias(s_dDet.mac), 32, nameDone);
}

/* MAP in SKY SPY's header: its drones on the map (skyspy_map.h), on this drone (its detail) or the
 * first live one; back here as it was. */
static void mapBack(void) { drawAll(); }
static void openMap(void)
{
    s_dragging = false;
    shell_drag_area(0, 0, 0, 0);
    skyspy_map_open(s_title, s_detail ? s_dKey : NULL, mapBack);
}

static void openDetail(int i)
{
    int f = feed();
    if (i < 0 || i >= count(f)) return;
    if (f == FD_CAP || f == FD_WD) {
        if (!s_dRow) s_dRow = (RbLiveRow *)heap_caps_malloc(sizeof(RbLiveRow), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_dRow || !rb_live_get(f == FD_CAP ? RBL_MODE : RBL_WD, i, s_dRow)) return;
    } else if (f == FD_DET) {
        const DashDet *d = detAt(i, s_detWant);
        if (!d) return;
        s_dDet = *d;
    } else if (f == FD_DRONE) {
        strlcpy(s_dKey, s_drones[i]->mac, sizeof(s_dKey));
    } else if (f == FD_MESH) {
        strlcpy(s_dKey, s_nodes[i]->id, sizeof(s_dKey));
    }
    shell_beep(1600, 20);
    s_detail = true;
    s_dTop = 0;
    drawAll();
}

/* A held button: the page's list zooms (ui_zoom.h), its first row staying
 * first; two fingers neither scroll nor swipe (nor on a detail). */
static bool zoomTick(void)
{
    const uz_rows_t m0 = rowsAt();
    int f = feed(), ay = 0;
    int r = ui_zoom_poll(s_detail || f < 0 ? NULL : &s_zoom[f], &ay);
    if (r == UZ_NONE) return false;
    s_dragging = false;
    if (r == UZ_STEP) {
        const uz_rows_t m = rowsAt();
        follow();
        setTop(uz_top(s_top, ay, listY(), m0.row_h, m.row_h, m.rows, count(f)));
        drawAll();
    }
    return true;
}

void blue_live_tick(void)
{
    if (!s_active || ui_kb_active()) return;
    if (skyspy_map_active()) {               /* SKY SPY's drones on the map: its own until it goes back */
        skyspy_map_tick();
        return;
    }
    if (zoomTick()) return;
    uint32_t now = millis();
    /* a finger dragging the list (or the detail) */
    int x0, y0, x, y;
    if (shell_drag(&x0, &y0, &x, &y)) {
        if (!s_dragging) { s_dragging = true; s_dragTop = s_detail ? s_dTop : s_top; }
        s_dragX0 = x0, s_dragY0 = y0, s_dragX = x, s_dragY = y;
        if (abs(x - x0) > 2 * abs(y - y0) && abs(x - x0) > 20) return;   /* going sideways: not a scroll */
        if (now - s_lastMs >= 40) {
            s_lastMs = now;
            if (s_detail) {
                int t = s_dragTop + (y0 - y) / DL_DY;
                int maxTop = s_dLines - (s_dy1 - s_dy0) / DL_DY;
                if (t > maxTop) t = maxTop;
                if (t < 0) t = 0;
                if (t != s_dTop) { s_dTop = t; drawDetail(false); }
            } else {
                follow();
                setTop(s_dragTop + (y0 - y) / rowsAt().row_h);
                drawList(false);
            }
        }
        return;
    }
    if (s_dragging) {                        /* lifted: sideways far enough is a swipe */
        s_dragging = false;
        int dx = s_dragX - s_dragX0, dy = s_dragY - s_dragY0;
        if (abs(dx) >= 60 && abs(dy) < 40) {
            blue_live_touch(dx > 0 ? TOUCH_SWIPE_RIGHT : TOUCH_SWIPE_LEFT, s_dragX, s_dragY);
            return;
        }
    }
    /* the pages follow the wardrive switch */
    int was = s_npages;
    buildPages();
    if (s_npages != was) { s_top = 0; drawAll(); return; }
    if (now - s_lastMs < 150) return;
    s_lastMs = now;
    int f = feed();
    if (f == FD_DRONE) dronesRefresh();
    if (f == FD_MESH) nodesRefresh();
    if (s_detail) {
        if (now - s_lastFull >= 1000) { s_lastFull = now; drawDetail(false); }
        return;
    }
    follow();
    if (now - s_lastFull >= 500) s_lastFull = now;
    drawList(false);
}

bool blue_live_touch(touch_event_t ev, int x, int y)
{
    if (!s_active) return false;
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (skyspy_map_active()) return skyspy_map_touch(ev, x, y);
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
        if (s_detail) { closeDetail(); return true; }
        if (ev == TOUCH_SWIPE_RIGHT && s_page == 0) { leave(); return true; }   /* right from the first page: back */
        if (s_npages > 1) {
            s_page = (s_page + (ev == TOUCH_SWIPE_LEFT ? 1 : s_npages - 1)) % s_npages;
            s_top = s_newSince = 0;
            s_seq = rb_live_seq(feed() == FD_WD ? RBL_WD : RBL_MODE);
            if (feed() == FD_MESH) nodesRefresh();
            shell_beep(1500, 15);
            drawAll();
        }
        return true;
    }
    if (ev != TOUCH_TAP) return true;
    /* the header's right half: DETECTOR's MENU, a detection's NAME, SKY SPY's MAP */
    if (y < LIST_Y && x > LCD_W / 2) {
        if (feed() == FD_DRONE) openMap();
        else if (s_detail && feed() == FD_DET) openName();
        else if (!s_detail && detHere()) openMenu();
        return true;
    }
    /* DETECTOR with nothing caught yet: its watch list, all of it one button */
    if (!s_detail && detHere() && !count(feed()) && y >= LIST_Y) {
        openMenu();
        return true;
    }
    /* the panel's edge: no hit zones there (the header is in it), nor on the bottom bar */
    if (y < LIST_Y || x < 12 || x > LCD_W - 12 || y >= UI_BODY_H) return true;
    if (s_detail) {
        closeDetail();
        return true;
    }
    int y0 = listY();
    const uz_rows_t m = rowsAt();
    int k = (y - y0) / m.row_h;
    if (k < m.rows) openDetail(s_top + k);
    return true;
}

bool blue_live_back(void)
{
    if (!s_active) return false;
    if (skyspy_map_active()) {               /* a card on the map first, then its USR2: back to the list */
        if (!dash_embed_back()) skyspy_map_button(1);
        return true;
    }
    if (s_detail) closeDetail();
    else leave();
    return true;
}

bool blue_live_button(int btn)
{
    if (!s_active) return false;
    if (ui_kb_active()) return true;
    if (skyspy_map_active()) return skyspy_map_button(btn);
    if (btn == 0 && !s_detail && detHere() && !count(feed())) {   /* USR1 on DETECTOR's watch list: its menu */
        openMenu();
        return true;
    }
    if (btn == 1) {                          /* USR2: back */
        if (s_detail) closeDetail();
        else leave();
        return true;
    }
    if (s_detail) {                          /* USR1: the next lines */
        int per = (s_dy1 - s_dy0) / DL_DY;
        s_dTop = s_dTop + per < s_dLines ? s_dTop + per : 0;
        drawDetail(true);
        return true;
    }
    int n = count(feed()), rows = rowsOnScreen();
    follow();
    setTop(s_top + rows < n ? s_top + rows : 0);
    shell_beep(1500, 15);
    drawList(false);
    return true;
}

bool blue_live_peek(const char *id, char *l1, size_t n1, uint16_t *c1, char *l2, size_t n2, uint16_t *c2)
{
    int f = feedFor(id);
    if (f < 0) return false;
    if (f == FD_DRONE) dronesRefresh();
    if (f == FD_MESH) nodesRefresh();
    /* drones: the one heard last, not the first one heard */
    LvRow o;
    bool got;
    if (f == FD_DRONE) {
        DashDrone *d[DASH_DRONES];
        int n = dash_drones(d);
        got = n > 0;
        if (got) { memset(&o, 0, sizeof(o)); droneRow(*d[0], o); }
    } else if (f == FD_DET) {                     /* this firmware's kind, not the open list's */
        const DashDet *d = detAt(0, detWantFor(id));
        got = d != NULL;
        if (got) { memset(&o, 0, sizeof(o)); detRow(*d, o); }
    } else {
        got = row(f, 0, o);
    }
    if (!got) return false;
    /* two lines of size 2 across the block (app_blue.cpp), each whole: as a row, a part's short
     * form, then the line without its minor parts, then the name and its signal, the name alone;
     * a name too long for a line takes both */
    const int room = LCD_W - 2 * UI_SAFE_X;
    *c1 = o.l[2].t[0] ? o.l[2].c : o.l[0].c;
    bool fit = false;
    for (int k = 0; k < 4 && !fit; ++k) {
        bool alt = k & 1, drop = k & 2;
        char a[96] = "";
        for (int i = 0; i < 3; ++i) {
            const Seg &p = o.l[i];
            if (!p.t[0] || (drop && p.minor)) continue;
            if (a[0]) strlcat(a, " ", sizeof(a));
            strlcat(a, alt && p.alt[0] ? p.alt : p.t, sizeof(a));
        }
        snprintf(l1, n1, "%s%s%s", a, o.r[0].t[0] ? "  " : "", o.r[0].t);
        fit = shell_text_w(l1, 2) <= room;
    }
    const Seg *key = NULL;
    for (int i = 0; i < 3; ++i)
        if (o.l[i].key && o.l[i].t[0]) key = &o.l[i];
    if (!fit && key) {
        const char *kt = key->alt[0] ? key->alt : key->t;
        *c1 = key->c;
        snprintf(l1, n1, "%s  %s", kt, o.r[0].t);
        if (shell_text_w(l1, 2) > room) snprintf(l1, n1, "%s", kt);
        if (shell_text_w(l1, 2) > room) {
            char ln[2][UI_WRAP_LEN];
            int n = lines2(kt, room, ln, 2);
            snprintf(l1, n1, "%s", n > 0 ? ln[0] : "");
            snprintf(l2, n2, "%s", n > 1 ? ln[1] : "");
            *c2 = key->c;
            return true;
        }
    }
    /* line 2: who and where; the name in its address's place where the two would not go in, or
     * the address alone */
    snprintf(l2, n2, "%s%s%s", o.s.t, o.s.t[0] && o.s2.t[0] ? " " : "", o.s2.t);
    *c2 = o.s2.t[0] && o.s2.c != C_DIM ? o.s2.c : C_WHITE;
    if (shell_text_w(l2, 2) > room) {
        bool name = o.s.minor && o.s2.t[0];
        snprintf(l2, n2, "%s", name ? o.s2.t : o.s.t);
        *c2 = name && o.s2.c != C_DIM ? o.s2.c : C_WHITE;
    }
    return true;
}
