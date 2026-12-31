#pragma once
/**
 * fox_sweep.h - the Foxhunter's spin sweep. fox_sweep.cpp.
 *
 * Hold a directional antenna (the yagi-24: about 9.5 dBi, 50-60 deg beam,
 * 18 dB front to back) and turn once in place. Every advert of the target
 * the Foxhunter hears is put in a 5 deg heading bin (the IMU's relative
 * heading, imu.h; mean power per bin), the bins are smoothed over +-20 deg,
 * and the bearing is the power-weighted centre of the strongest lobe (the
 * bins within 3 dB of the smoothed peak).
 *
 * There is no compass: bearings are relative to the way the hunter faced
 * when the sweep started (0 = that way, clockwise). Afterwards the turn
 * readout says how far to turn to face the bearing, from the live heading.
 *
 * With GPS (wdGpsFix: the source the settings pick, phone or onboard) each sweep also
 * keeps where it was taken, the IMU heading gets a true north from a few
 * steps of steady walking (the GPS's course, onboard or the phone's; a 20 m
 * straight walk for a GPS with no course), and the bearings from two or more
 * places cross at the target's estimated position (fox_fix.cpp).
 *
 * Driven from FOXHUNTER's SWEEP view (fox_hunt.cpp) and `fox sweep`
 * (mode_ctl.cpp: USB, the Bluetooth console, the phone app).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FSW_BINS    72                /* 5 deg */
#define FSW_BIN_DEG (360 / FSW_BINS)
#define FSW_EMPTY   0                 /* a bin with no advert (RSSI is never 0) */

enum { FSW_IDLE, FSW_SWEEP, FSW_DONE };

/* Height: the same samples by where the Recon's back points (imu_pitch), 5 deg bins from -90 (down)
 * to +90 (up), taken while it faces the bearing (within 25 deg) once there is one: tilt it up and
 * down there and the best height shows (a drone in the air, a device a floor up). */
#define FSW_EBINS   36
#define FSW_EBIN_DEG 5

typedef struct {
    int state;
    bool imu;           /* an IMU answered (without one there is no sweep) */
    bool fix;           /* a bearing could be estimated */
    float bearing;      /* deg from the start direction, clockwise, 0..360 */
    float peak_deg;     /* the strongest single bin's centre */
    int peak;           /* dBm, smoothed peak */
    int floor;          /* dBm, median of the heard bins */
    int width;          /* deg, the lobe within 3 dB of the peak */
    int contrast;       /* dB, peak over floor */
    int cover;          /* deg of the circle with at least one advert */
    int turned;         /* deg turned (the span of headings reached) */
    int n;              /* adverts binned */
    float rel;          /* the live heading from the start direction, 0..360 */
    float turn;         /* deg to turn to face the bearing, -180..180, + = right */
    float rate;         /* deg/s, + = clockwise */
    uint32_t ms;        /* since the sweep started */
    const char *quality;   /* "GOOD", "FAIR", "WEAK", "" (no fix) */
    bool pos;           /* where the sweep started (GPS) */
    double lat, lon;
    float acc;
    bool north;         /* true north known: true_bearing is good */
    float true_bearing; /* deg true */
    uint32_t north_age; /* ms since north was learnt */
    const char *north_how;   /* "walk" (GPS track) or "set" (by hand) */
    float pitch;        /* where the back points now, deg above the horizon (imu_pitch) */
    bool efix;          /* a best height could be estimated: heard over 20 deg of tilt or more */
    float elev;         /* the best height, deg above the horizon */
    float tilt;         /* deg to tilt to face it, + = up */
} fsw_result_t;

/* Another radio's hunt (fox_hunt.cpp: FPV's receiver, the SDR): sweeps run for `name` (its log's
 * target) whatever Foxhunter does; NULL or "" gives them back to Foxhunter's target. */
void fsw_set_owner(const char *name);
/* Whom the sweeps are for now: that other radio's hunt, else Foxhunter's target ("" none). */
void fsw_hunted(char out[18]);
bool fsw_start(void);         /* false: no IMU, or Foxhunter has no target */
/* A live sweep (FOXHUNTER's SWEEP view): it never ends by itself and each bin keeps the mean of
 * about its last 6 adverts, so the plot and its bearing follow the turning as it goes, as long as
 * it runs. */
bool fsw_start_live(void);
bool fsw_live(void);          /* a live sweep runs */
/* The live sweep's length (SETTINGS > MODES > FOX SWEEP, `fox sweep mode`, NVS recon-ui/swonce):
 * CONTINUOUS (the default) turn after turn until STOP or WALK; ONE TURN ends after a full turn and
 * holds its result (logged, as a spin's). */
bool fsw_one_turn(void);
void fsw_set_one_turn(bool on);
void fsw_stop(void);          /* keeps the result; a spin's bearing goes into the crossing log */
/* WALK: a live sweep ends, its bearing kept (and logged, as a spin's): true when it has one. */
bool fsw_lock(void);
void fsw_clear(void);
int fsw_state(void);
void fsw_tick(void);          /* shell loop: ends the sweep after a full turn; north (fsw_north_tick) in every mode */
void fsw_result(fsw_result_t *r);
/* The bins (mean dBm, FSW_EMPTY = not heard), bin i centred on i * 5 deg. */
void fsw_bins(int8_t out[FSW_BINS]);
/* The same bins, smoothed as the bearing uses them. */
void fsw_smooth(int8_t out[FSW_BINS]);
/* `FOXSWEEP {...}` and `FOXGEO {...}` on the console. */
void fsw_line(void);
void fsw_geo_line(void);

/* ---------------------------------------------- GPS, north, the crossing */
bool fsw_position(double *lat, double *lon, float *acc);
/* true heading = imu_heading() + offset; false when not learnt (or stale) */
bool fsw_north(float *offset, uint32_t *age_ms, const char **how);
void fsw_set_north(float facing_true);       /* the Recon faces this (deg true) now */
void fsw_clear_north(void);
void fsw_north_tick(void);                   /* shell loop (fsw_tick, whatever runs): learns north from a walk */

typedef struct {
    double lat, lon;
    float acc;
    float imu_brg;      /* the bearing in the IMU's frame (add the north offset for true) */
    int width, contrast;
    char quality[5];
    uint32_t ms;
} fsw_fix_t;
void fsw_log_add(const char *target, double lat, double lon, float acc, float imu_brg, int width, int contrast,
                 const char *quality);
int fsw_log_count(void);                     /* the last 8 sweeps of this target, 30 min (0 while another is hunted) */
bool fsw_log_get(int i, fsw_fix_t *f, float *true_brg);   /* true_brg NAN without north */
void fsw_log_clear(void);

typedef struct {
    bool ok;
    double lat, lon;
    float err_m;        /* 1 sigma */
    int n;              /* lines used */
    bool here;          /* dist / brg from where the Recon is now */
    float dist_m, brg_true;
} fsw_est_t;
void fsw_estimate(fsw_est_t *e);

/* The Foxhunter's NimBLE callback, for each advert of the target (any task); left out while another
 * radio's hunt owns the sweep (fsw_set_owner). That hunt's own readings: fsw_sample. */
void fox_sweep_sample(int rssi);
void fsw_sample(int rssi);
