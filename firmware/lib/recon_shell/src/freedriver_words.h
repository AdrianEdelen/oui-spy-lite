#pragma once
/**
 * freedriver_words.h - what FREEDRIVER says of a network, in a few plain words, their colour and their mark:
 * the same in its row, in the live part and on its page (app_freedriver.cpp) and on the map
 * (freedriver_map.cpp).
 */
#include <Arduino.h>
#include <stdio.h>

#include "freedriver.h"
#include "netcheck_core.h"
#include "shell.h"

static inline const char *fd_name(const freedriver_row_t *r) { return r->ssid[0] ? r->ssid : "NO NAME"; }

static inline void fd_ago(uint32_t at, char *o, size_t n)
{
    uint32_t m = (millis() - at) / 60000u;
    if (m < 1) snprintf(o, n, "JUST NOW");
    else if (m < 120) snprintf(o, n, "%lu MIN AGO", (unsigned long)m);
    else snprintf(o, n, "%lu H AGO", (unsigned long)(m / 60));
}

static inline void fd_dist_text(float d, char *o, size_t n)
{
    if (d < 1000) snprintf(o, n, "%d M", (int)(d + 0.5f));
    else snprintf(o, n, "%.1f KM", d / 1000.0f);
}

/* What a check found (15 characters at most but one: whole at size 3 in the live part). */
static inline const char *fd_result(int res)
{
    switch (res) {
    case NC_INET: return "INTERNET WORKS";
    case NC_PORTAL: return "SIGN-IN PAGE";
    case NC_NOUPLINK: return "NO INTERNET";
    case NC_NODHCP: return "NO ADDRESS GIVEN";
    case NC_NOJOIN: return "DID NOT CONNECT";
    }
    return "NOT CHECKED YET";
}

/* A check cut short on the move (netcheck_core.h nc_cut): no answer of the network's, it is tried again when it
 * is heard. */
static inline const char *fd_cut(const char *why) { return strcmp(why, NC_WHY_PAST) ? "RAN OUT OF TIME" : "DROVE PAST IT"; }

/* What is known of it: what a check found; CHECKING NOW while the C5 is on it; else its beacon's word, why
 * it is not checked, or NOT CHECKED YET. heard, rssi: its network's, the loudest of its access points. */
static inline const char *fd_word(const freedriver_row_t *r, bool heard, int rssi)
{
    if (freedriver_checking_net(r)) return "CHECKING NOW";
    if (r->res != NC_NONE) return fd_result(r->res);
    if (nc_iw_says(r->iw) == NC_PORTAL) return "ASKS FOR SIGN-IN";   /* (802.11u: a sign-in step first, ASRA) */
    if (heard && freedriver_on() && rssi < freedriver_min_rssi()) return "TOO WEAK TO CHECK";
    if (!heard && nc_cut(r->last, r->why)) return fd_cut(r->why);
    return "NOT CHECKED YET";
}

static inline uint16_t fd_word_col(const freedriver_row_t *r)
{
    if (r->res == NC_INET || freedriver_checking_net(r)) return C_ACCENT;
    if (r->res == NC_NONE || r->res == NC_PORTAL) return C_TITLE;
    return C_DIM;                                 /* nothing to be had there */
}

/* Its signal while heard; else how far off it is, when the GPS can tell that from here; else how long ago. */
static inline void fd_num(const freedriver_row_t *r, bool heard, int rssi, char *o, size_t n)
{
    if (heard) {
        snprintf(o, n, "%d DBM", rssi);
        return;
    }
    bool here;
    const float d = freedriver_dist(r, &here);
    if (d < 0 || here) {
        fd_ago(freedriver_newest(r), o, n);
        return;
    }
    char m[12];
    fd_dist_text(d, m, sizeof m);
    snprintf(o, n, "%s AWAY", m);
}

/* The marks: a tick, the internet works; a !, a sign-in page first; a cross, nothing to be had; a dot, not
 * checked yet. The map's pins have them too. */
typedef struct { uint8_t w, h; uint16_t row[8]; } fd_glyph_t;
static const fd_glyph_t k_fd_tick = { 9, 7, { 0x003, 0x007, 0x18E, 0x1DC, 0x0F8, 0x070, 0x020 } };
static const fd_glyph_t k_fd_bang = { 3, 8, { 7, 7, 7, 7, 2, 0, 7, 7 } };
static const fd_glyph_t k_fd_cross = { 7, 7, { 0x63, 0x77, 0x3E, 0x1C, 0x3E, 0x77, 0x63 } };

/* Drawn centred on cx, cy with fill(x, y, w, h). */
template <class F> static inline void fd_glyph(const fd_glyph_t &g, int cx, int cy, F fill)
{
    const int x0 = cx - g.w / 2, y0 = cy - g.h / 2;
    for (int j = 0; j < g.h; ++j)
        for (int i = 0; i < g.w;) {
            if (!(g.row[j] >> (g.w - 1 - i) & 1)) { ++i; continue; }
            int k = i;
            while (k < g.w && (g.row[j] >> (g.w - 1 - k) & 1)) ++k;
            fill(x0 + i, y0 + j, k - i, 1);
            i = k;
        }
}

/* Nothing to show yet: why, in two lines at most, each whole at size 2 on the map too (31 characters). */
static inline void fd_hint(const char *l[2])
{
    if (freedriver_old()) {
        l[0] = "THE C5 NEEDS NEWER FIRMWARE";
        l[1] = "UPDATE IT IN THE PHONE APP";
        return;
    }
    l[0] = freedriver_open_heard() > 0 ? "NETWORKS HEARD, NAMES COMING" : "NO OPEN NETWORK HEARD YET";
    l[1] = freedriver_on() ? "" : "TURN CHECK ON TO TRY EACH ONE";
}
