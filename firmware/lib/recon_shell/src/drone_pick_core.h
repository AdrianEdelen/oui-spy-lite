#pragma once
/**
 * drone_pick_core.h - SKY SPY's drones on the map (skyspy_map.cpp): the drone the map opens on, the
 * next and the previous one, its place among them, and the lines of the band over the map that say
 * which drone it is, how high, how fast, how far and where its pilot is, each line whole.
 *
 * Live is SKY SPY's own: heard within the time the caller passes, DASH_LIVE_MS (rb_dash.h), the
 * same as the "N LIVE" in SKY SPY's header. The order is SKY SPY's list: the drone first heard most
 * lately at the top, then by address (two first heard in the same millisecond keep one order).
 * Times are millis(); ages are taken from `now`, so the order holds across the clock's wrap.
 *
 * Plain C, no allocation (host-tested: test/host/drone_pick_test.cpp).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DP_MAX 64               /* drones looked at, at most (DASH keeps 12) */

typedef struct {
    const char *key;            /* its own address, as DASH keys it */
    uint32_t first, last;       /* millis() when it was first and last heard */
    bool pos;                   /* it has sent a position */
} dp_drone_t;

/* Heard within live_ms of now. */
bool dp_live(uint32_t now, uint32_t last, uint32_t live_ms);

/* The live drones of ds[0..n-1] in SKY SPY's order: their indices into ds in out (room for n); how
 * many. */
int dp_order(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms, int *out);

/* The drone the map opens on: the first live one in that order that has a position, else the first
 * live one; -1 when none is live. */
int dp_first(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms);

/* The live drone after (dir > 0) or before (dir < 0) the one keyed cur, round the ends; one that is
 * not live now (gone quiet, or gone from ds) is placed where it would be by cur_first, its first
 * heard. cur NULL or "": the first live one (dir > 0) or the last. -1 when none is live. */
int dp_step(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms, const char *cur, uint32_t cur_first, int dir);

/* cur's place among the live drones, from 1 (0: it is not live), and how many are live. */
int dp_place(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms, const char *cur, int *count);

/* Metres between two points (haversine), and as the map's scale bar writes them: 450M, 1.2KM, 12KM. */
double dp_dist_m(double la1, double lo1, double la2, double lo2);
void dp_dist(char *out, size_t n, double m);

/* ------------------------------------------------------------ the band */
#define DP_LINES    6
#define DP_LINE_LEN 48

/* What each line is, for its colour: a live drone's name (SKY SPY's red), a quiet one's (dim), its
 * readings (white), what is missing (dim, as SKY SPY's NO POSITION), its pilot (the title colour, as
 * SKY SPY's PILOT), and NO LIVE DRONES (the title colour). */
enum { DP_INK_NAME, DP_INK_QUIET, DP_INK_DATA, DP_INK_NOTE, DP_INK_PILOT, DP_INK_HEAD };

typedef struct {
    const char *name;           /* SKY SPY's name for it (alias, else Remote ID, else address); NULL: none picked */
    bool live;
    uint32_t ago_ms;            /* since it was last heard */
    uint32_t live_ms;           /* DASH_LIVE_MS: "NONE HEARD IN THE LAST 60S" */
    bool pos;                   /* lat, lon, alt and spd are its */
    double lat, lon;
    float alt, spd;             /* the height SKY SPY shows (above the ground when it sends it, else above
                                   sea level), m; m/s */
    bool pilot;                 /* plat, plon: where its pilot is */
    double plat, plon;
    bool me;                    /* mlat, mlon: this Recon's own fix */
    double mlat, mlon;
} dp_info_t;

/* The band's lines, each at most cols characters (size 2 text: 8 px a character), a line longer than
 * that wrapped at a space (or, with none, split) and never cut; each line's ink. How many lines; 0
 * when they will not go in DP_LINES (cols under 20). */
int dp_lines(const dp_info_t *in, int cols, char lines[][DP_LINE_LEN], uint8_t *ink);

/* The header's count: "2 OF 3 LIVE" while cur is live, else "3 LIVE" ("0 LIVE": none). */
void dp_status(char *out, size_t n, int place, int count);

#ifdef __cplusplus
}
#endif
