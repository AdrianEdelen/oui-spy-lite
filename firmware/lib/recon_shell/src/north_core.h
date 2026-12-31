/**
 * north_core.h - true north for the IMU's heading from a few steps of steady walking (fox_fix.cpp
 * fsw_north_tick): plain C, no hardware, tested on the host (test/host/north_test.cpp).
 *
 * The IMU has no compass: its heading (imu.h imu_heading, the gyro's yaw) starts wherever it
 * started. Walking with the Recon pointed ahead, the way the GPS says it is going (its course) is
 * the way the Recon points, so north = course - yaw. The course is the GPS's own, measured with the
 * fix (gpsMotion, rb_gps.h), from whichever GPS is in use, and either counts: the Recon's onboard
 * receiver (RMC's speed and course, from the C5) on its own with no phone at all, or the phone's
 * (`gps phone ... <mps> <crs>`). A GPS that gives no course leaves north to the 20 m track learner
 * (fox_fix.cpp north_learn).
 *
 * Looks come about 10 a second. A run of them sets north once it has gone on NORTH_WALK_MS (4.5 s)
 * with NORTH_WALK_FIXES (4) new fixes or more in it, every look of it:
 *   - walking: a course given, a speed of NORTH_WALK_MPS (0.8 m/s) or more, a fix no older than
 *     NORTH_WALK_GAP_MS (3 s) and no worse than NORTH_WALK_ACC_M (15 m);
 *   - steady: the course within +-10 deg over the run (its most minus its least, NORTH_WALK_SPREAD
 *     20 deg at most), and the IMU's yaw too (no turning, no spin).
 * North is then the run's mean course minus its mean yaw: the Recon's heading at the run's middle
 * reads the course. A look that breaks a run starts the next one if it is walking; a run that sets
 * north starts the next one too, so a steady walk sets north again every 4.5 s, the newer replacing
 * the older. Standing, a slow walk, a wandering course, turning or spinning never set it.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NORTH_WALK_MPS    0.8f    /* walking: the GPS's speed, m/s */
#define NORTH_WALK_MS     4500u   /* a steady run this long sets north */
#define NORTH_WALK_FIXES  4       /* new fixes in that run, at the least */
#define NORTH_WALK_SPREAD 20.0f   /* deg: course and yaw each within +-10 over the run */
#define NORTH_WALK_GAP_MS 3000u   /* a fix older than this, or looks this far apart, end a run */
#define NORTH_WALK_ACC_M  15.0f   /* a fix worse than this is no walk (as the 20 m learner's) */

typedef struct {
    uint8_t  on;          /* a run is under way */
    uint16_t fixes;       /* new fixes in it */
    uint32_t start_ms;    /* its first look */
    uint32_t last_ms;     /* its newest look */
    uint32_t fix_ms;      /* when the newest fix in it was taken */
    float    crs0, yaw0;  /* its first look's course and yaw: the rest are measured from them */
    float    clo, chi;    /* course - crs0 (within +-180), the least and the most */
    float    ylo, yhi;    /* yaw - yaw0, the least and the most */
    float    csum, ysum;  /* the same, summed for the means */
    uint32_t n;           /* looks in it */
    float    metres;      /* walked over it (speed x time) */
} north_walk_t;

void north_walk_reset(north_walk_t *w);   /* no run */

/* One look. ms: now (millis). motion: the GPS in use gave a speed and course with its fix; mps that
 * speed, crs that course (degrees true, 0..360; negative: none), fix_ms when that fix was taken,
 * acc its accuracy in metres. yaw: imu_heading() now (degrees, a running count, not wrapped).
 * 1 when this look ends a run that sets north: *north (0 <= north < 360) so that true heading =
 * yaw + *north, and *metres walked over the run (either may be NULL); else 0. */
int north_walk_look(north_walk_t *w, uint32_t ms, int motion, float mps, float crs, uint32_t fix_ms, float acc,
                    float yaw, float *north, float *metres);

#ifdef __cplusplus
}
#endif
