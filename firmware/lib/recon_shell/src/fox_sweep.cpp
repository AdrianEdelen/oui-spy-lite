/**
 * fox_sweep.cpp - see fox_sweep.h.
 */
#include "fox_sweep.h"

#include <Arduino.h>
#include <Preferences.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fox_probe.h"
#include "imu.h"
#include "rb_modectl.h"
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

extern bool fox_running(void) __attribute__((weak));

#define SWEEP_MAX_MS  120000          /* a sweep left running ends by itself */
#define SWEEP_FULL    370             /* deg turned: a full turn and a little */
#define LOBE_DB       3
#define LIVE_N        6               /* a live sweep: each bin the mean of about its last 6 adverts */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static float s_pw[FSW_BINS];          /* sum of the adverts' power, mW */
static uint16_t s_cnt[FSW_BINS];
static volatile int s_state = FSW_IDLE;
static volatile int s_n;
static float s_h0;                    /* imu_heading() at the start */
static float s_lo, s_hi;              /* the span of relative headings reached */
static uint32_t s_t0, s_t1;
static bool s_pos;                    /* where it started */
static double s_lat, s_lon;
static float s_acc;
static char s_target[18];
static char s_owner[18];              /* another radio's hunt (fsw_set_owner), "" Foxhunter's */
static float s_epw[FSW_EBINS];        /* height: the same, by imu_pitch */
static uint16_t s_ecnt[FSW_EBINS];
static volatile float s_faceBrg = NAN;   /* the bearing as last estimated (fsw_result), NAN none */
static volatile bool s_live;          /* this sweep runs until stopped and follows the turning (fsw_start_live) */
static int8_t s_oneTurn = -1;         /* the live sweep ends after a full turn (NVS recon-ui/swonce); -1 not read */

bool fsw_one_turn(void)
{
    if (s_oneTurn < 0) {
        Preferences p;
        s_oneTurn = 0;
        if (p.begin("recon-ui", true)) {
            s_oneTurn = p.getBool("swonce", false) ? 1 : 0;
            p.end();
        }
    }
    return s_oneTurn == 1;
}

void fsw_set_one_turn(bool on)
{
    s_oneTurn = on ? 1 : 0;
    Preferences p;
    if (p.begin("recon-ui", false)) {
        p.putBool("swonce", on);
        p.end();
    }
}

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

static void sample(int rssi)
{
    if (s_state != FSW_SWEEP || rssi >= 0 || rssi < -127) return;
    float rel = wrap360(imu_heading() - s_h0);
    int b = (int)lroundf(rel / FSW_BIN_DEG) % FSW_BINS;
    float mw = powf(10.0f, rssi / 10.0f);
    /* height: facing the bearing (once there is one), by where the back points */
    float brg = s_faceBrg;
    int e = -1;
    if (isnan(brg) || fabsf(wrap180(brg - rel)) <= 25.0f) {
        e = (int)lroundf((imu_pitch() + 90.0f) / FSW_EBIN_DEG);
        e = e < 0 ? 0 : e >= FSW_EBINS ? FSW_EBINS - 1 : e;
    }
    portENTER_CRITICAL(&s_mux);
    if (s_live && s_cnt[b] >= LIVE_N) {         /* live: the oldest weigh less, so the plot follows now */
        s_pw[b] *= (float)(LIVE_N - 1) / LIVE_N;
        s_cnt[b] = LIVE_N - 1;
    }
    s_pw[b] += mw;
    if (s_cnt[b] < 65535) s_cnt[b]++;
    if (e >= 0) {
        if (s_live && s_ecnt[e] >= LIVE_N) {
            s_epw[e] *= (float)(LIVE_N - 1) / LIVE_N;
            s_ecnt[e] = LIVE_N - 1;
        }
        s_epw[e] += mw;
        if (s_ecnt[e] < 65535) s_ecnt[e]++;
    }
    s_n = s_n + 1;
    portEXIT_CRITICAL(&s_mux);
}

/* Foxhunter's target heard: its sweep's, not another radio's (an FPV or SDR hunt on screen while
 * Foxhunter goes on hunting its own target: those adverts are not that hunt's signal). */
void fox_sweep_sample(int rssi)
{
    if (s_owner[0]) return;
    sample(rssi);
}

void fsw_sample(int rssi) { sample(rssi); }

void fsw_set_owner(const char *name)
{
    strlcpy(s_owner, name ? name : "", sizeof s_owner);
}

void fsw_hunted(char out[18])
{
    out[0] = 0;
    if (s_owner[0]) strlcpy(out, s_owner, 18);
    else fox_hunt_id(out);                      /* Foxhunter's: its MAC, or a probe hunt's key */
}

static bool start(bool live)
{
    if (!imu_ok()) return false;
    char t[18];
    if (s_owner[0]) {
        strlcpy(t, s_owner, sizeof t);          /* another radio's hunt */
    } else {
        if (!fox_running || !fox_running()) return false;
        fox_hunt_id(t);                         /* its MAC, or a probe hunt's key */
    }
    if (!t[0]) return false;
    portENTER_CRITICAL(&s_mux);
    memset(s_pw, 0, sizeof(s_pw));
    memset(s_cnt, 0, sizeof(s_cnt));
    memset(s_epw, 0, sizeof(s_epw));
    memset(s_ecnt, 0, sizeof(s_ecnt));
    s_n = 0;
    portEXIT_CRITICAL(&s_mux);
    s_faceBrg = NAN;
    s_h0 = imu_heading();
    s_pos = fsw_position(&s_lat, &s_lon, &s_acc);
    strlcpy(s_target, t, sizeof(s_target));
    s_lo = s_hi = 0;
    s_t0 = s_t1 = millis();
    s_live = live;
    s_state = FSW_SWEEP;
    if (live) Serial.printf("[FOX] live sweep started, target %s: turn slowly, face the strongest, then WALK\n", t);
    else Serial.printf("[FOX] sweep started, target %s: turn once, slowly (about 30 deg/s)\n", t);
    return true;
}

bool fsw_start(void) { return start(false); }
bool fsw_start_live(void) { return start(true); }
bool fsw_live(void) { return s_state == FSW_SWEEP && s_live; }

/* The sweep ends and its result stays. Its bearing goes into the crossing log (fox_fix.cpp)
 * when `keep`: a spin that ended, a live sweep locked for WALK; not a live sweep left. */
static void stop(bool keep)
{
    if (s_state != FSW_SWEEP) return;
    s_t1 = millis();
    s_state = FSW_DONE;
    s_live = false;
    if (!s_pos) s_pos = fsw_position(&s_lat, &s_lon, &s_acc);   /* the fix came during the turn */
    fsw_result_t r;
    fsw_result(&r);
    if (keep && r.fix && s_pos && strcmp(r.quality, "WEAK"))
        fsw_log_add(s_target, s_lat, s_lon, s_acc, wrap360(s_h0 + r.bearing), r.width, r.contrast, r.quality);
    if (r.fix)
        Serial.printf("[FOX] sweep done: bearing %.0f deg (from the start direction), peak %d dBm, lobe %d deg, "
                      "%d dB over the floor, %d adverts over %d deg\n",
                      r.bearing, r.peak, r.width, r.contrast, r.n, r.cover);
    else
        Serial.printf("[FOX] sweep done: no bearing (%d adverts over %d deg)\n", r.n, r.cover);
}

void fsw_stop(void) { stop(!s_live); }

bool fsw_lock(void)
{
    if (s_state != FSW_SWEEP) return s_state == FSW_DONE;
    stop(true);
    fsw_result_t r;
    fsw_result(&r);
    return r.fix;
}

void fsw_clear(void)
{
    s_state = FSW_IDLE;
    s_live = false;
    portENTER_CRITICAL(&s_mux);
    memset(s_pw, 0, sizeof(s_pw));
    memset(s_cnt, 0, sizeof(s_cnt));
    memset(s_epw, 0, sizeof(s_epw));
    memset(s_ecnt, 0, sizeof(s_ecnt));
    s_n = 0;
    portEXIT_CRITICAL(&s_mux);
    s_faceBrg = NAN;
}

int fsw_state(void) { return s_state; }

void fsw_tick(void)
{
    /* North from the GPS track whatever runs, not only while Foxhunter does: the heading the app
     * draws on its map (hdg.cpp) needs it in every mode, and so do FPV's and the SDR's sweeps. It
     * does nothing between its once-a-second track points. */
    fsw_north_tick();
    if (s_state == FSW_IDLE) return;
    if (!s_owner[0] && (!fox_running || !fox_running())) {   /* Foxhunter stopped: nothing to keep */
        fsw_clear();
        return;
    }
    if (s_state == FSW_DONE) {
        /* after the spin: a beep each time you come round to face the best
         * signal (within 5 deg), again once you have turned 12 deg away */
        static bool facing;
        static uint32_t beep_ms;
        fsw_result_t r;
        fsw_result(&r);
        if (!r.fix) return;
        float a = fabsf(r.turn);
        if (!facing && a <= 5.0f && millis() - beep_ms > 400) {
            facing = true;
            beep_ms = millis();
            shell_beep(RB_PIEZO_HZ, 60);            /* on the piezo's resonance, its loudest */
        } else if (facing && a > 12.0f) {
            facing = false;
        }
        return;
    }
    if (s_state != FSW_SWEEP) return;
    float rel = imu_heading() - s_h0;
    if (rel < s_lo) s_lo = rel;
    if (rel > s_hi) s_hi = rel;
    if (s_live && !fsw_one_turn()) return;      /* CONTINUOUS: turn after turn, until STOP or WALK */
    if (s_hi - s_lo >= SWEEP_FULL || millis() - s_t0 > SWEEP_MAX_MS) {
        stop(true);                             /* a full turn: its result kept, its bearing logged */
        shell_beep(3600, 80);                   /* a step under the facing beep */
    }
}

/* Each bin is the mean power of its adverts (in dBm), not the strongest:
 * with a few adverts per bin the strongest is mostly the luckiest fade. */
void fsw_bins(int8_t out[FSW_BINS])
{
    float pw[FSW_BINS];
    uint16_t n[FSW_BINS];
    portENTER_CRITICAL(&s_mux);
    memcpy(pw, s_pw, sizeof(pw));
    memcpy(n, s_cnt, sizeof(n));
    portEXIT_CRITICAL(&s_mux);
    for (int i = 0; i < FSW_BINS; ++i) {
        int v = n[i] ? (int)lroundf(10.0f * log10f(pw[i] / n[i])) : FSW_EMPTY;
        if (n[i] && v >= 0) v = -1;
        out[i] = (int8_t)v;
    }
}

/* Each heard bin with its heard neighbours over +-20 deg (triangle weights,
 * weighted by their advert counts), averaged as power: narrower than the
 * yagi's 50-60 deg beam, so its shape stays and the fades go. Simulated
 * (55 deg beam, 18 dB F/B, 3.5 dB fading, 20-60 deg/s turns, 400 sweeps):
 * median bearing error 3.5 deg, 90 % within 10 deg; +-10 deg gave 15. */
#ifndef SM_HALF
#define SM_HALF 4
#endif
static void smooth_pw(const float *pw, const uint16_t *cnt, float *out)
{
    for (int i = 0; i < FSW_BINS; ++i) {
        out[i] = NAN;
        if (!cnt[i]) continue;
        float p = 0, w = 0;
        for (int k = -SM_HALF; k <= SM_HALF; ++k) {
            int j = (i + k + FSW_BINS) % FSW_BINS;
            if (!cnt[j]) continue;
            float wk = (float)(SM_HALF + 1 - abs(k));
            p += wk * pw[j];                      /* the sum: bins with more adverts count more */
            w += wk * cnt[j];
        }
        out[i] = 10.0f * log10f(p / w);
    }
}

static void smooth(float *out)
{
    float pw[FSW_BINS];
    uint16_t n[FSW_BINS];
    portENTER_CRITICAL(&s_mux);
    memcpy(pw, s_pw, sizeof(pw));
    memcpy(n, s_cnt, sizeof(n));
    portEXIT_CRITICAL(&s_mux);
    smooth_pw(pw, n, out);
}

void fsw_smooth(int8_t out[FSW_BINS])
{
    float s[FSW_BINS];
    smooth(s);
    for (int i = 0; i < FSW_BINS; ++i) out[i] = isnan(s[i]) ? FSW_EMPTY : (int8_t)lroundf(s[i]);
}

static int cmp_f(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

void fsw_result(fsw_result_t *r)
{
    memset(r, 0, sizeof(*r));
    r->state = s_state;
    r->imu = imu_ok();
    r->quality = "";
    r->rate = imu_rate();
    float off;
    r->north = fsw_north(&off, &r->north_age, &r->north_how);
    if (!r->north_how) r->north_how = "";
    r->pitch = imu_pitch();
    if (s_state == FSW_IDLE) return;
    /* height: the smoothed best of the tilt bins (+-10 deg, triangle weights), once heard over 20 deg */
    {
        float epw[FSW_EBINS];
        uint16_t en[FSW_EBINS];
        portENTER_CRITICAL(&s_mux);
        memcpy(epw, s_epw, sizeof(epw));
        memcpy(en, s_ecnt, sizeof(en));
        portEXIT_CRITICAL(&s_mux);
        int lo = -1, hi = -1, best = -1;
        float bestDb = -1e9f;
        for (int i = 0; i < FSW_EBINS; ++i) {
            if (!en[i]) continue;
            if (lo < 0) lo = i;
            hi = i;
            float p = 0, w = 0;
            for (int k = -2; k <= 2; ++k) {
                int j = i + k;
                if (j < 0 || j >= FSW_EBINS || !en[j]) continue;
                float wk = (float)(3 - abs(k));
                p += wk * epw[j];
                w += wk * en[j];
            }
            float db = 10.0f * log10f(p / w);
            if (db > bestDb) { bestDb = db; best = i; }
        }
        if (best >= 0 && (hi - lo) * FSW_EBIN_DEG >= 20) {
            r->efix = true;
            r->elev = best * FSW_EBIN_DEG - 90.0f;
            r->tilt = r->elev - r->pitch;
        }
    }
    r->pos = s_pos;
    r->lat = s_lat;
    r->lon = s_lon;
    r->acc = s_acc;
    r->rel = wrap360(imu_heading() - s_h0);
    r->turned = (int)lroundf(s_hi - s_lo);
    if (r->turned > 360) r->turned = 360;
    r->ms = (s_state == FSW_SWEEP ? millis() : s_t1) - s_t0;
    r->n = s_n;

    int8_t b[FSW_BINS];
    float s[FSW_BINS], heard[FSW_BINS];
    fsw_bins(b);
    smooth(s);
    int nh = 0, pk = -1, raw_pk = -1;
    for (int i = 0; i < FSW_BINS; ++i) {
        if (b[i] == FSW_EMPTY) continue;
        heard[nh++] = s[i];
        if (pk < 0 || s[i] > s[pk]) pk = i;
        if (raw_pk < 0 || b[i] > b[raw_pk]) raw_pk = i;
    }
    r->cover = nh * FSW_BIN_DEG;
    if (nh < 3) return;                         /* too little to call */
    qsort(heard, nh, sizeof(float), cmp_f);
    float floor_db = heard[nh / 2];
    float peak_db = s[pk];

    /* The lobe: out from the peak while the smoothed bins stay within 3 dB,
     * stepping over at most one unheard bin. Its centre is the power-
     * weighted mean direction of its bins. */
    float cx = 0, cy = 0;
    int width = 1;
    {
        float w = 1.0f, a = pk * FSW_BIN_DEG * (float)M_PI / 180.0f;
        cx += w * cosf(a);
        cy += w * sinf(a);
    }
    for (int dir = -1; dir <= 1; dir += 2) {
        int gap = 0;
        for (int k = 1; k < FSW_BINS / 2; ++k) {
            int i = (pk + dir * k + FSW_BINS) % FSW_BINS;
            if (b[i] == FSW_EMPTY) {
                if (++gap > 1) break;
                continue;
            }
            if (s[i] < peak_db - LOBE_DB) break;
            gap = 0;
            float w = powf(10.0f, (s[i] - peak_db) / 10.0f);
            float a = i * FSW_BIN_DEG * (float)M_PI / 180.0f;
            cx += w * cosf(a);
            cy += w * sinf(a);
            width++;
        }
    }
    r->fix = true;
    r->bearing = wrap360(atan2f(cy, cx) * 180.0f / (float)M_PI);
    s_faceBrg = r->bearing;                     /* the height bins take what is heard facing it */
    r->peak_deg = raw_pk * FSW_BIN_DEG;
    r->peak = (int)lroundf(peak_db);
    r->floor = (int)lroundf(floor_db);
    r->width = width * FSW_BIN_DEG;
    r->contrast = (int)lroundf(peak_db - floor_db);
    r->turn = wrap180(r->bearing - r->rel);
    if (r->north) r->true_bearing = wrap360(s_h0 + r->bearing + off);
    /* GOOD: a full turn and a clear lobe; WEAK: the circle reads nearly flat
     * (the target is close, behind something, or the omni is fitted) */
    if (r->contrast >= 8 && r->turned >= 330) r->quality = "GOOD";
    else if (r->contrast >= 4) r->quality = "FAIR";
    else r->quality = "WEAK";
}

void fsw_line(void)
{
    static const char *const k_state[] = { "idle", "sweeping", "done" };
    fsw_result_t r;
    fsw_result(&r);
    int8_t b[FSW_BINS];
    fsw_bins(b);
    int8_t sm[FSW_BINS];
    fsw_smooth(sm);
    char bins[FSW_BINS * 5 + 4], sms[FSW_BINS * 5 + 4];
    int o = 0, q = 0;
    for (int i = 0; i < FSW_BINS; ++i) {
        o += snprintf(bins + o, sizeof(bins) - o, i ? ",%d" : "%d", b[i]);
        q += snprintf(sms + q, sizeof(sms) - q, i ? ",%d" : "%d", sm[i]);
    }
    Serial.printf("FOXSWEEP {\"state\":\"%s\",\"live\":%s,\"mode\":\"%s\",\"imu\":%s,\"fix\":%s,\"bearing\":%.1f,\"peak_deg\":%.0f,\"peak\":%d,"
                  "\"floor\":%d,\"width\":%d,\"contrast\":%d,\"quality\":\"%s\",\"cover\":%d,\"turned\":%d,\"n\":%d,"
                  "\"rel\":%.1f,\"turn\":%.1f,\"rate\":%.0f,\"ms\":%lu,\"bin_deg\":%d,\"bins\":[%s],\"smooth\":[%s]}\n",
                  k_state[r.state], fsw_live() ? "true" : "false", fsw_one_turn() ? "once" : "continuous",
                  r.imu ? "true" : "false", r.fix ? "true" : "false", r.bearing, r.peak_deg, r.peak,
                  r.floor, r.width, r.contrast, r.quality, r.cover, r.turned, r.n, r.rel, r.turn, r.rate,
                  (unsigned long)r.ms, FSW_BIN_DEG, bins, sms);
}

/* The GPS part, its own line (FOXSWEEP is long already):
 *   FOXGEO {"pos","lat","lon","acc","north","how","north_age","true_bearing",
 *           "est":{"lat","lon","err","n","dist","brg"} | null,
 *           "lines":[{"lat","lon","brg","width","q","ago"},...]}            */
void fsw_geo_line(void)
{
    fsw_result_t r;
    fsw_result(&r);
    fsw_est_t e;
    fsw_estimate(&e);
    String o = "FOXGEO {";
    char t[160];
    if (r.pos) snprintf(t, sizeof(t), "\"pos\":true,\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f", r.lat, r.lon, r.acc);
    else snprintf(t, sizeof(t), "\"pos\":false");
    o += t;
    snprintf(t, sizeof(t), ",\"north\":%s,\"how\":\"%s\",\"north_age\":%lu", r.north ? "true" : "false", r.north_how,
             (unsigned long)(r.north_age / 1000));
    o += t;
    if (r.north && r.fix) snprintf(t, sizeof(t), ",\"true_bearing\":%.1f", r.true_bearing);
    else snprintf(t, sizeof(t), ",\"true_bearing\":null");
    o += t;
    if (e.ok) {
        snprintf(t, sizeof(t), ",\"est\":{\"lat\":%.7f,\"lon\":%.7f,\"err\":%.0f,\"n\":%d", e.lat, e.lon, e.err_m, e.n);
        o += t;
        if (e.here) {
            snprintf(t, sizeof(t), ",\"dist\":%.0f,\"brg\":%.0f", e.dist_m, e.brg_true);
            o += t;
        }
        o += "}";
    } else {
        o += ",\"est\":null";
    }
    o += ",\"lines\":[";
    int n = fsw_log_count();
    for (int i = 0; i < n; ++i) {
        fsw_fix_t f;
        float tb;
        if (!fsw_log_get(i, &f, &tb)) continue;
        if (isnan(tb)) snprintf(t, sizeof(t), "%s{\"lat\":%.7f,\"lon\":%.7f,\"brg\":null", i ? "," : "", f.lat, f.lon);
        else snprintf(t, sizeof(t), "%s{\"lat\":%.7f,\"lon\":%.7f,\"brg\":%.1f", i ? "," : "", f.lat, f.lon, tb);
        o += t;
        snprintf(t, sizeof(t), ",\"width\":%d,\"q\":\"%s\",\"ago\":%lu}", f.width, f.quality,
                 (unsigned long)((millis() - f.ms) / 1000));
        o += t;
    }
    o += "]}";
    Serial.println(o.c_str());
}
