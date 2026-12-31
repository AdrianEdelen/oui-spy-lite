/**
 * fox_fix.cpp - the spin sweep on the map (fox_sweep.h): where each sweep
 * was taken, true north for the IMU's relative heading, and the target's
 * estimated position where the bearings cross.
 *
 * Position: wdGpsFix() (rb_wardrive.h). With the GPS source setting (phone
 * GPS or onboard, PR #7) it answers from whichever source the settings pick,
 * and only with a fresh fix (onboard under 5 s, phone under 10 s; the phone
 * sends about once a second); before that, the onboard GPS (the C5's
 * SAM-M10Q).
 *
 * True north: the IMU heading has an arbitrary zero. Walking with the Recon
 * (and its yagi) pointed ahead, the way the GPS says it is going is where the
 * Recon faces, so offset = course - heading. Learnt by itself in any mode, two
 * ways, both "walk":
 *   - a few steps (north_core.h): the course the GPS measured with each fix
 *     (gpsMotion), from whichever GPS is in use, either counts: the Recon's
 *     onboard receiver alone, no phone needed, or the phone's. 4.5 s at
 *     0.8 m/s or more, the course and the IMU's yaw each steady within
 *     +-10 deg. Each such learn replaces the one before.
 *   - 20 m: the GPS track of a straight walk of 20 m or more, for a GPS that
 *     gives no course (none has come for CAL_WINDOW_MS), blended with the
 *     older offset, which fades.
 * Or set by hand (`fox sweep north <deg>`: the Recon faces <deg> true now).
 * The gyro drifts a little, so an offset is trusted for NORTH_MAX_MS.
 *
 * Crossing: each sweep with a position and a true bearing is a line; the
 * point closest to all of them (least squares, each weighted by its lobe
 * width and range) is the estimate, with a 1-sigma radius from its
 * covariance. Needs two lines crossing at 10 deg or more, the point ahead of
 * every sweeper.
 */
#include "fox_sweep.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <strings.h>

#include "imu.h"
#include "north_core.h"
#include "rb_gps.h"            /* gpsFix, gpsMotion: the fix in use, its own speed and course (either GPS) */
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

/* The position from the GPS source the settings pick (rb_wardrive.h); weak
 * so an image without the wardriver links. */
extern bool wdGpsFix(double &lat, double &lon, float &acc) __attribute__((weak));

#define NORTH_MAX_MS  (15UL * 60 * 1000)
#define LOG_MAX_MS    (30UL * 60 * 1000)
#define CAL_MIN_M     20.0f           /* straight walk that sets north */
#define CAL_WINDOW_MS 40000
#define CAL_SPREAD    12.0f           /* deg the heading may wander over it */
#define WALK_LOOK_MS  100             /* the few-steps learner looks 10 times a second */
#define EARTH_R       6371000.0

static float wrap360(float d)
{
    d = fmodf(d, 360.0f);
    return d < 0 ? d + 360.0f : d;
}

static float wrap180(float d)
{
    d = wrap360(d);
    return d >= 180.0f ? d - 360.0f : d;
}

bool fsw_position(double *lat, double *lon, float *acc)
{
    if (wdGpsFix) return wdGpsFix(*lat, *lon, *acc);
    return false;
}

/* metres east / north of (lat0, lon0) */
static void enu(double lat0, double lon0, double lat, double lon, double *x, double *y)
{
    *x = (lon - lon0) * M_PI / 180.0 * EARTH_R * cos(lat0 * M_PI / 180.0);
    *y = (lat - lat0) * M_PI / 180.0 * EARTH_R;
}

/* ------------------------------------------------------------ north */
static float s_off;                   /* true heading = imu_heading() + s_off */
static float s_offW;                  /* its weight (metres walked behind it) */
static uint32_t s_offMs;
static bool s_offOk;
static const char *s_offHow = "";

bool fsw_north(float *offset, uint32_t *age_ms, const char **how)
{
    if (!s_offOk || millis() - s_offMs > NORTH_MAX_MS) return false;
    if (offset) *offset = s_off;
    if (age_ms) *age_ms = millis() - s_offMs;
    if (how) *how = s_offHow;
    return true;
}

void fsw_set_north(float facing_true)
{
    s_off = wrap360(facing_true - imu_heading());
    s_offW = 50;
    s_offMs = millis();
    s_offOk = true;
    s_offHow = "set";
}

void fsw_clear_north(void) { s_offOk = false; }

typedef struct { double lat, lon; float acc, h; uint32_t ms; } track_t;
#define TRACK_N 48
static track_t s_trk[TRACK_N];
static int s_trkN, s_trkHead;          /* ring: s_trkHead = next slot */
static uint32_t s_trkMs;

static const track_t *trk(int i) { return &s_trk[(s_trkHead - s_trkN + i + TRACK_N) % TRACK_N]; }

static void north_learn(void)
{
    if (s_trkN < 3) return;
    const track_t *b = trk(s_trkN - 1);
    /* the latest start point CAL_MIN_M back along the track */
    int k = -1;
    for (int i = s_trkN - 2; i >= 0; --i) {
        const track_t *a = trk(i);
        if (b->ms - a->ms > CAL_WINDOW_MS) break;
        double x, y;
        enu(a->lat, a->lon, b->lat, b->lon, &x, &y);
        float need = CAL_MIN_M;
        if (1.5f * (a->acc + b->acc) > need) need = 1.5f * (a->acc + b->acc);
        if (sqrt(x * x + y * y) >= need) { k = i; break; }
    }
    if (k < 0) return;
    const track_t *a = trk(k);
    double dx, dy;
    enu(a->lat, a->lon, b->lat, b->lon, &dx, &dy);
    double d = sqrt(dx * dx + dy * dy), path = 0;
    float sx = 0, sy = 0;
    for (int i = k; i < s_trkN; ++i) {
        const track_t *p = trk(i);
        if (i > k) {
            double x, y;
            enu(trk(i - 1)->lat, trk(i - 1)->lon, p->lat, p->lon, &x, &y);
            path += sqrt(x * x + y * y);
        }
        sx += sinf(p->h * (float)M_PI / 180.0f);
        sy += cosf(p->h * (float)M_PI / 180.0f);
    }
    if (d < 0.85 * path) return;                       /* not straight */
    float mean = atan2f(sx, sy) * 180.0f / (float)M_PI;
    for (int i = k; i < s_trkN; ++i)
        if (fabsf(wrap180(trk(i)->h - mean)) > CAL_SPREAD) return;   /* the Recon turned on the way */
    float course = (float)(atan2(dx, dy) * 180.0 / M_PI);
    float est = wrap360(course - mean);
    float w = (float)d;
    if (!s_offOk || millis() - s_offMs > NORTH_MAX_MS) {
        s_off = est;
        s_offW = w;
    } else {                                            /* blend, the older one fading */
        float wo = s_offW * 0.5f;
        float cx = wo * cosf(s_off * (float)M_PI / 180.0f) + w * cosf(est * (float)M_PI / 180.0f);
        float cy = wo * sinf(s_off * (float)M_PI / 180.0f) + w * sinf(est * (float)M_PI / 180.0f);
        s_off = wrap360(atan2f(cy, cx) * 180.0f / (float)M_PI);
        s_offW = wo + w;
    }
    s_offMs = millis();
    s_offOk = true;
    s_offHow = "walk";
    Serial.printf("[FOX] north from a %.0f m walk: course %.0f deg true, offset %.0f\n", d, wrap360(course), s_off);
    /* the next estimate starts from here */
    track_t last = *b;
    s_trkN = 1;
    s_trkHead = 1;
    s_trk[0] = last;
}

/* The few-steps learner (north_core.h): a look at the GPS in use and the IMU's yaw. */
static north_walk_t s_walk;
static uint32_t s_walkMs;
static uint32_t s_courseMs;           /* when the GPS in use last gave a course (0: never yet) */

static void walk_tick(void)
{
    uint32_t now = millis();
    if (now - s_walkMs < WALK_LOOK_MS) return;
    s_walkMs = now;
    double lat, lon;
    float acc = 99, mps = -1, crs = -1;
    uint32_t fixMs = 0;
    GpsUse use = GPS_USE_NONE;
    bool motion = gpsFix(lat, lon, acc, &use, &fixMs) && gpsMotion(mps, crs);
    if (motion && crs >= 0) s_courseMs = now ? now : 1;
    float north, metres;
    if (!north_walk_look(&s_walk, now, motion, mps, crs, fixMs, acc, imu_heading(), &north, &metres)) return;
    bool had = s_offOk && now - s_offMs <= NORTH_MAX_MS;
    float was = s_off;
    s_off = north;                    /* the newer replaces the older: it is now, and the gyro drifts */
    s_offW = metres;
    s_offMs = now;
    s_offOk = true;
    s_offHow = "walk";
    if (!had || fabsf(wrap180(north - was)) >= 2.0f)
        Serial.printf("[FOX] north from %.0f m of steady walking (the %s GPS's course): offset %.0f\n", metres,
                      gpsUseName(use), north);
}

void fsw_north_tick(void)
{
    if (!imu_ok()) return;
    walk_tick();
    if (millis() - s_trkMs < 1000) return;
    s_trkMs = millis();
    double lat, lon;
    float acc;
    if (!fsw_position(&lat, &lon, &acc) || acc > 15.0f) return;
    if (s_trkN) {
        const track_t *l = trk(s_trkN - 1);
        if (l->lat == lat && l->lon == lon) return;      /* no new fix */
    }
    track_t t = { lat, lon, acc, imu_heading(), (uint32_t)millis() };
    s_trk[s_trkHead] = t;
    s_trkHead = (s_trkHead + 1) % TRACK_N;
    if (s_trkN < TRACK_N) s_trkN++;
    /* the 20 m learner: for a GPS that gives no course (the few-steps learner has that one) */
    if (!s_courseMs || millis() - s_courseMs > CAL_WINDOW_MS) north_learn();
}

/* ------------------------------------------------------------ the log */
#define LOG_N 8
static fsw_fix_t s_log[LOG_N];
static int s_logN;
static char s_logTarget[18];

void fsw_log_add(const char *target, double lat, double lon, float acc, float imu_brg, int width, int contrast,
                 const char *quality)
{
    if (strcmp(target, s_logTarget)) {                  /* a new target: a new set of lines */
        s_logN = 0;
        strlcpy(s_logTarget, target, sizeof(s_logTarget));
    }
    if (s_logN == LOG_N) memmove(s_log, s_log + 1, sizeof(s_log[0]) * (LOG_N - 1)), s_logN--;
    fsw_fix_t *f = &s_log[s_logN++];
    f->lat = lat;
    f->lon = lon;
    f->acc = acc;
    f->imu_brg = imu_brg;
    f->width = width;
    f->contrast = contrast;
    strlcpy(f->quality, quality, sizeof(f->quality));
    f->ms = millis();
}

void fsw_log_clear(void) { s_logN = 0; }

int fsw_log_count(void)
{
    while (s_logN && millis() - s_log[0].ms > LOG_MAX_MS) {     /* old lines go */
        memmove(s_log, s_log + 1, sizeof(s_log[0]) * (LOG_N - 1));
        s_logN--;
    }
    /* another target hunted now: its lines are not this one's, nor where they cross (kept for it,
     * should it be hunted again; the new target's first line replaces them) */
    char t[18];
    fsw_hunted(t);
    if (strcasecmp(t, s_logTarget)) return 0;
    return s_logN;
}

bool fsw_log_get(int i, fsw_fix_t *f, float *true_brg)
{
    if (i < 0 || i >= fsw_log_count()) return false;
    *f = s_log[i];
    float off;
    *true_brg = fsw_north(&off, NULL, NULL) ? wrap360(f->imu_brg + off) : NAN;
    return true;
}

/* ------------------------------------------------------- the crossing */
void fsw_estimate(fsw_est_t *e)
{
    memset(e, 0, sizeof(*e));
    float off;
    int n = fsw_log_count();
    if (n < 2 || !fsw_north(&off, NULL, NULL)) return;
    double lat0 = s_log[n - 1].lat, lon0 = s_log[n - 1].lon;
    double px[LOG_N], py[LOG_N], ux[LOG_N], uy[LOG_N], sg[LOG_N], r[LOG_N];
    for (int i = 0; i < n; ++i) {
        enu(lat0, lon0, s_log[i].lat, s_log[i].lon, &px[i], &py[i]);
        double th = wrap360(s_log[i].imu_brg + off) * M_PI / 180.0;
        ux[i] = sin(th);
        uy[i] = cos(th);
        /* the bearing's 1-sigma: a quarter of the lobe, plus north's own error */
        sg[i] = (s_log[i].width / 4.0 + 4.0) * M_PI / 180.0;
        r[i] = 0;
    }
    /* the widest crossing angle between any two lines */
    double best = 0;
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j) {
            double s = fabs(ux[i] * uy[j] - uy[i] * ux[j]);
            if (s > best) best = s;
        }
    if (best < sin(10.0 * M_PI / 180.0)) return;        /* near parallel: no crossing */
    double x = 0, y = 0, a11 = 0, a12 = 0, a22 = 0;
    for (int it = 0; it < 3; ++it) {
        a11 = a12 = a22 = 0;
        double b1 = 0, b2 = 0;
        for (int i = 0; i < n; ++i) {
            double nx = uy[i], ny = -ux[i];                  /* the line's normal */
            double range = it ? (r[i] > 10 ? r[i] : 10) : 100;
            double w = 1.0 / (sg[i] * sg[i] * range * range);   /* 1 / (m^2) across the line */
            double d = nx * px[i] + ny * py[i];
            a11 += w * nx * nx;
            a12 += w * nx * ny;
            a22 += w * ny * ny;
            b1 += w * nx * d;
            b2 += w * ny * d;
        }
        double det = a11 * a22 - a12 * a12;
        if (det <= 0) return;
        x = (a22 * b1 - a12 * b2) / det;
        y = (a11 * b2 - a12 * b1) / det;
        for (int i = 0; i < n; ++i) r[i] = (x - px[i]) * ux[i] + (y - py[i]) * uy[i];
    }
    for (int i = 0; i < n; ++i)
        if (r[i] < 0) return;                            /* behind a sweeper: the lines do not meet */
    double det = a11 * a22 - a12 * a12;
    double err = sqrt((a11 + a22) / det);                /* sqrt(trace of the inverse) */
    if (err > 2000 || sqrt(x * x + y * y) > 5000) return;
    e->ok = true;
    e->n = n;
    e->lat = lat0 + y / EARTH_R * 180.0 / M_PI;
    e->lon = lon0 + x / (EARTH_R * cos(lat0 * M_PI / 180.0)) * 180.0 / M_PI;
    e->err_m = (float)err;
    double hx, hy, hlat, hlon;
    float hacc;
    if (fsw_position(&hlat, &hlon, &hacc)) {             /* from here */
        enu(hlat, hlon, e->lat, e->lon, &hx, &hy);
        e->dist_m = (float)sqrt(hx * hx + hy * hy);
        e->brg_true = wrap360((float)(atan2(hx, hy) * 180.0 / M_PI));
        e->here = true;
    }
}
