/**
 * fox_track_core.h - the fox track: a hunt's signal where it was heard, a point a second
 * (fox_track.cpp runs it on the Recon and the OUI SPY): plain C, no hardware, tested on the host
 * (test/host/fox_track_test.cpp).
 *
 * A second of a hunt with at least one reading of the target is one point: the readings' mean
 * (in mW, then back to dBm), the strongest of them, how many there were, the radio most of them
 * came by, and where the board was (lat, lon, accuracy, the phone's GPS or the onboard one). A
 * second with readings and no fix is not kept, only counted. The points go in a ring of an hour
 * (FT_RING_N), each with an index that only goes up; a new hunt empties the ring and takes a new
 * id, the index going on from where it was.
 *
 * From the points, kept up to date as each one comes:
 *   the hot spot   the strongest place: each second's power taken with the seconds within 2 s
 *                  either side of it (FT_SMOOTH_MS, each weighed by its readings, up to 5), the
 *                  point where that is greatest
 *   the centroid   the points within 6 dB of the hot spot, each weighed by its power (smoothed
 *                  the same way) against the hot spot's
 * and, a slice at a time (ft_fit_step), the grid fit: RSSI = P0 - 10 n log10 r over a grid round
 * the track (the phone's tri.dart, the track's places standing for its nodes), P0 taken from the
 * readings at each cell, the best cell refined by its 5 x 5 posterior mean, the error the radius
 * that holds 68 % of the posterior. Two grids of the same cells, as one can't be both: a fine one
 * over the walk and a little round it (a fox the walk went round or near, whose valley is a few
 * metres wide), then a wide one (a fox past where the walk went; one whose best cell is on its
 * edge is grown twice as wide, twice at most, else there is no result); the better of the two.
 *
 * For FPV and the SDR (fox_hunt.h fox_src_t) a reading is the receiver's dB over its floor less
 * 100, as their hunts carry it everywhere, so every number here is in dBm or on that scale.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The radio a reading came by: FT_PROBE is a Wi-Fi probe request for the network a probe hunt
 * hunts (fox_probe_core.h), whoever sent it. */
enum { FT_BLE, FT_WIFI, FT_ZIGBEE, FT_FPV, FT_SDR, FT_PROBE, FT_KINDS };
const char *ft_kind_name(int kind);          /* "ble" "wifi" "zigbee" "fpv" "sdr" "probe" */
/* Where a fix came from (rb_gps.h GpsUse). */
enum { FT_GPS_PHONE = 1, FT_GPS_ONBOARD = 2 };
const char *ft_gsrc_name(int gsrc);          /* "phone" "onboard" */

#define FT_RING_N    3600                    /* points kept: an hour of seconds */
#define FT_PAGE_MAX  120                     /* points one `fox track` prints at most */
#define FT_SMOOTH_MS 2000                    /* the hot spot's smoothing, either side */
#define FT_GAP_MS    10000                   /* consecutive points further apart: a stretch not seen */

/* 10^(rssi / 10): a reading's power in mW, rssi -127 .. 0 (clamped). */
float ft_mw(int rssi);

/* One second's readings, as they come (fox_track_feed adds them under its lock). */
typedef struct {
    float mw;                                /* the readings' power, summed, mW */
    uint16_t n;                              /* readings */
    uint16_t cnt[FT_KINDS];                  /* by radio */
    int8_t max;                              /* the strongest, dBm (n > 0) */
} ft_acc_t;
/* A reading: -127 .. -1 dBm (anything else, or a kind past FT_KINDS, is left out). */
void ft_acc_add(ft_acc_t *a, int kind, int rssi);

/* Where the board was (gpsFixNow), in 1e-7 degrees. */
typedef struct {
    int32_t lat7, lon7;
    float acc;                               /* m */
    uint8_t gsrc;                            /* FT_GPS_* */
} ft_fix_t;

typedef struct {
    uint32_t i;                              /* its index: 1, 2, ... never 0, never the same twice */
    uint32_t ms;                             /* when its second began (millis) */
    int32_t lat7, lon7;
    float mw;                                /* the readings' mean power, mW */
    float smw;                               /* the same with the seconds within FT_SMOOTH_MS */
    uint16_t n;                              /* readings */
    uint16_t acc_dm;                         /* the fix's accuracy, decimetres */
    int8_t rssi;                             /* the mean in dBm, rounded */
    int8_t max;                              /* the strongest, dBm */
    uint8_t kind;                            /* FT_*: the radio most of its readings came by */
    uint8_t gsrc;                            /* FT_GPS_* */
} ft_pt_t;

/* A place worked out from the points (the hot spot, the centroid). */
typedef struct {
    bool ok;
    int32_t lat7, lon7;
    float rssi;                              /* dBm: the hot spot's smoothed power; the centroid's points' mean */
    uint32_t i;                              /* the hot spot: its point's index */
    int n;                                   /* the centroid: its points */
} ft_spot_t;

typedef struct {
    ft_pt_t *ring;                           /* the caller's: cap points */
    int cap, head, n;                        /* head: where the oldest is */
    uint32_t h;                              /* the hunt's id, 0 before the first */
    uint32_t next_i;                         /* the next point's index */
    uint32_t nofix;                          /* seconds of this hunt with readings and no fix */
    uint32_t ver;                            /* goes up with every change */
    int hot;                                 /* the hot spot's place (0 the oldest), -1 none */
    float smin, smax;                        /* the smoothed powers' range, mW (n > 0) */
    int32_t bb[4];                           /* lat7 min, lon7 min, lat7 max, lon7 max (n > 0) */
    ft_spot_t cen;                           /* the centroid */
} ft_track_t;

void ft_init(ft_track_t *t, ft_pt_t *ring, int cap);
/* A new hunt (or `fox track clear`): the ring empty, the seconds with no fix 0, its id h. */
void ft_hunt(ft_track_t *t, uint32_t h);
/* A second closed, its readings a: a point at fix, the oldest going when the ring is full; with no
 * fix (NULL), a second with no fix counted. True when a point was kept. */
bool ft_close(ft_track_t *t, const ft_acc_t *a, uint32_t sec_ms, const ft_fix_t *fix);
int ft_count(const ft_track_t *t);
const ft_pt_t *ft_at(const ft_track_t *t, int k);   /* k = 0 the oldest; NULL past the newest */
uint32_t ft_last_i(const ft_track_t *t);            /* the newest's index, 0 with none */
/* The points with an index over since, oldest first: the place of the first (*first) and how
 * many, at most max; *more when there are more after them. */
int ft_after(const ft_track_t *t, uint32_t since, int max, int *first, bool *more);
bool ft_hot(const ft_track_t *t, ft_spot_t *out);
bool ft_centroid(const ft_track_t *t, ft_spot_t *out);

/* ------------------------------------------------------------------------ lines */
/* v / 1e7 with its 7 places, as %.7f prints it: "-45.1234567". The length. */
int ft_fmt_deg7(char *out, size_t cap, int32_t v7);
/* FOXPT {"h","i","ago","src","rssi","max","n","lat","lon","acc","gsrc"} and its newline. */
int ft_fmt_pt(char *out, size_t cap, uint32_t h, const ft_pt_t *p, uint32_t now_ms);
/* OK fox track <h> <count> <last i> <more 0|1> <nofix>, no newline. */
int ft_fmt_ok(char *out, size_t cap, uint32_t h, int count, uint32_t last, bool more, uint32_t nofix);

/* ---------------------------------------------------------------- the grid fit */
#define FT_FIT_G        40                   /* cells a side */
#define FT_FIT_BINS     12                   /* the track's places: its box cut in 12 a side at most */
#define FT_FIT_SP       ((FT_FIT_BINS + 1) * (FT_FIT_BINS + 1))
#define FT_FIT_MIN_PTS  8                    /* points a fit needs */
#define FT_FIT_MIN_SPAN 5.0f                 /* m the track must span */
#define FT_FIT_EXP      2.7f                 /* the path-loss exponent n */
#define FT_FIT_SIGMA    4.0f                 /* dB, a place's reading */
#define FT_FIT_GROW     2                    /* the wide grid grown twice as wide, at most this often */

typedef struct {
    bool ok;
    uint32_t h;                              /* the hunt it is of */
    uint32_t ms;                             /* when it began (millis) */
    uint32_t upto;                           /* the newest point it used */
    int32_t lat7, lon7;
    float err;                               /* m: the radius holding 68 % of the posterior */
    float p0;                                /* dBm at 1 m there */
    int pts;                                 /* places it used */
} ft_fitres_t;

typedef struct { float x, y, a, w; } ft_place_t;   /* m east, m north of the box's middle; dBm; weight */

enum { FT_FIT_IDLE, FT_FIT_RUN, FT_FIT_DONE };
/* One grid's answer: where, its error, its least chi^2, the share of its posterior on its edge. */
typedef struct { bool ok; float x, y, err, chimin, edge; } ft_grid_t;
typedef struct {
    int state;
    int stage;                               /* 0 the fine grid, 1 the wide one */
    int ns, next;                            /* places; the next cell */
    int grow;                                /* the wide grid grown so far */
    ft_place_t sp[FT_FIT_SP];
    float chi[FT_FIT_G * FT_FIT_G];          /* each cell's chi^2, then its posterior */
    int32_t lat7c, lon7c;                    /* the frame's middle */
    float kx7, ky7;                          /* m per 1e-7 deg east, north */
    float span;                              /* m, the track's box */
    float x0, y0, cell;                      /* the grid now */
    float p0p, wp, sumw, c;                  /* P0's prior and its weight, every weight, 10 n / log2(100) */
    ft_grid_t fine, wide;
    ft_fitres_t res;
} ft_fit_t;

/* A fit of the track as it is now (the hunt's radio for P0's prior: kind); false when there is too
 * little to fit (f->state is then FT_FIT_DONE with no result). */
bool ft_fit_begin(ft_fit_t *f, const ft_track_t *t, int kind, uint32_t now_ms);
/* Some more of it: about budget place-cell sums (a cell costs one a place), or, once a grid's cells
 * are done, its answer (a posterior over every cell: a step of its own, whatever the budget); true
 * once it is all done (f->res then holds its result). */
bool ft_fit_step(ft_fit_t *f, int budget);
/* The next step is a grid's answer (so a caller can give it a pass of its own). */
bool ft_fit_finishing(const ft_fit_t *f);
/* log2(x) for x > 0, within 0.001 (in the fit's 10 n log10 r, 0.004 dB). */
float ft_log2(float x);

/* FOXEST {"h","n","src","hot":{"lat","lon","rssi","i"}|null,"cen":{"lat","lon","rssi","n"}|null,
 * "fit":{"lat","lon","err","p0","pts","ago"}|null} and its newline: t NULL with no hunt running,
 * fit NULL with no fit of this hunt. */
int ft_fmt_est(char *out, size_t cap, const ft_track_t *t, const ft_fitres_t *fit, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
