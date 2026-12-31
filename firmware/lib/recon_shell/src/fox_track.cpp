/**
 * fox_track.cpp - the fox track on the board (fox_track.h): the hunt's readings gathered a second
 * at a time from whichever task hears them, each second closed from the shell loop into a point
 * at where the board was then, `fox track` and `fox est` on the console, and the grid fit a slice
 * a pass while something shows it. The Recon and the OUI SPY both build it.
 */
#include "fox_track.h"

#include <Arduino.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <stdio.h>
#include <string.h>

#include "rb_gps.h"
#include "rb_pace.h"
#include "rb_out_redirect.h"   /* last: Serial = USB + the Bluetooth console */

/* Foxhunter's (blue_modes mode_foxhunter.cpp), weak: an image without it links. */
extern bool fox_running(void) __attribute__((weak));
extern void fox_target(char out[18]) __attribute__((weak));
extern size_t fox_probe(uint8_t out[32]) __attribute__((weak));
/* fox_probe.cpp: Foxhunter's hunt by its key, a probe hunt's included ("P" and 16 hex digits). */
extern void fox_hunt_id(char out[18]) __attribute__((weak));
/* The Recon's screen (fox_hunt.cpp): another radio's hunt in FOXHUNTER's views while it runs, its
 * name ("FPV R6 5843") and its radio (FT_FPV, FT_SDR). */
extern bool fox_hunt_src_key(char *out, size_t n, int *kind) __attribute__((weak));

#define KEY_N        48
#define POS_AT_MS    500               /* the position: half way through the second */
#define FIT_WANT_MS  60000             /* fits are worked out for a minute after the last ask */
#define FIT_EVERY_MS 10000             /* a new one at most every 10 s ... */
#define FIT_NEW_PTS  5                 /* ... and only with 5 points more */
#define FIT_PASS_US  1500              /* a pass gives a fit about 1.5 ms ... */
#define FIT_STEP     800               /* ... in steps of 800 place-cell sums, a few tenths of a ms each */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static ft_acc_t s_acc;                 /* the second being gathered: any task, under s_mux */
static volatile uint8_t s_take;        /* the radios the hunt takes readings from (1 << FT_*), 0 none */

/* the shell loop's own */
static ft_track_t s_trk;
static bool s_ready;
static bool s_on;                      /* a hunt runs */
static char s_key[KEY_N];              /* whose the ring is: "FOX AA:BB:CC:DD:EE:FF", "FPV R6 5843" */
static uint32_t s_secMs;               /* when the second being gathered began */
static bool s_posTaken, s_posOk;
static ft_fix_t s_pos;                 /* where the board was half way through it */
static uint32_t s_nextH;
static ft_fit_t *s_fit;                /* PSRAM, while fits are wanted */
static ft_fitres_t s_fitRes;           /* the latest finished, of this hunt */
static uint32_t s_fitWant;             /* when one was last asked for, 0 never */
static uint32_t s_fitH, s_fitMs, s_fitUpto;   /* the last one begun */

/* ------------------------------------------------------------------ readings */
void fox_track_feed(int kind, int rssi)
{
    if (kind < 0 || kind >= FT_KINDS || !(s_take & (1u << kind))) return;
    portENTER_CRITICAL(&s_mux);
    ft_acc_add(&s_acc, kind, rssi);
    portEXIT_CRITICAL(&s_mux);
}

void fox_track_ble(int rssi) { fox_track_feed(FT_BLE, rssi); }

static void drop_acc(void)
{
    portENTER_CRITICAL(&s_mux);
    memset(&s_acc, 0, sizeof s_acc);
    portEXIT_CRITICAL(&s_mux);
}

/* ----------------------------------------------------------------- the hunt */
/* The hunt running now (its name in key, "" none) and the radios it takes. */
static uint8_t hunt_now(char *key, size_t n)
{
    int kind = -1;
    key[0] = 0;
    if (fox_hunt_src_key && fox_hunt_src_key(key, n, &kind) && key[0])
        return kind >= 0 && kind < FT_KINDS ? (uint8_t)(1u << kind) : 0;
    key[0] = 0;
    if (!fox_running || !fox_target || !fox_running()) return 0;
    char t[18];
    if (fox_hunt_id) fox_hunt_id(t);
    else fox_target(t);
    if (!t[0]) return 0;
    snprintf(key, n, "FOX %s", t);
    if (fox_probe && fox_probe(nullptr)) return (uint8_t)(1u << FT_PROBE);   /* a probe hunt: its requests alone */
    return (uint8_t)((1u << FT_BLE) | (1u << FT_WIFI) | (1u << FT_ZIGBEE));
}

/* A hunt's id: one up each time, from a number picked at random once a boot, so a hunt after a
 * restart has another id than the one before it (the app keeps its points by it). Never 0. */
static uint32_t new_id(void)
{
    if (!s_nextH) s_nextH = 1 + esp_random() % 900000u;
    uint32_t h = s_nextH++;
    if (!s_nextH) s_nextH = 1;
    return h;
}

static void fresh_track(void)
{
    if (!s_trk.ring) {                 /* PSRAM: an hour of points (100 KB), once */
        ft_pt_t *r = (ft_pt_t *)heap_caps_malloc(FT_RING_N * sizeof(ft_pt_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (r) {
            s_trk.ring = r;
            s_trk.cap = FT_RING_N;
        }
    }
    ft_hunt(&s_trk, new_id());
    drop_acc();
    s_fitRes.ok = false;
    s_fitH = 0;
    if (s_fit) s_fit->state = FT_FIT_IDLE;
}

static bool take_fix(ft_fix_t *f)
{
    double la, lo;
    float acc;
    GpsUse u = GPS_USE_NONE;
    if (!gpsFixNow(la, lo, acc, &u) || u == GPS_USE_NONE) return false;
    f->lat7 = (int32_t)lround(la * 1e7);
    f->lon7 = (int32_t)lround(lo * 1e7);
    f->acc = acc;
    f->gsrc = u == GPS_USE_PHONE ? FT_GPS_PHONE : FT_GPS_ONBOARD;
    return true;
}

/* ------------------------------------------------------------------ the fit */
static void fit_service(uint32_t now)
{
    if (!s_fitWant || now - s_fitWant > FIT_WANT_MS) {   /* nothing shows it: none worked out, its memory back */
        if (s_fit) {
            heap_caps_free(s_fit);
            s_fit = nullptr;
        }
        return;
    }
    if (!s_fit) {
        s_fit = (ft_fit_t *)heap_caps_malloc(sizeof(ft_fit_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_fit) return;
        s_fit->state = FT_FIT_IDLE;
    }
    if (s_fit->state == FT_FIT_RUN) {
        uint32_t t0 = micros();
        for (int k = 0; k < 8 && micros() - t0 < FIT_PASS_US; ++k) {
            bool answer = ft_fit_finishing(s_fit);   /* a grid's answer (its posterior: a few ms): a pass alone */
            if (answer && k) break;
            if (ft_fit_step(s_fit, FIT_STEP) || answer) break;
        }
        if (s_fit->state == FT_FIT_DONE && s_fit->res.ok && s_fit->res.h == s_trk.h) s_fitRes = s_fit->res;
        return;
    }
    uint32_t last = ft_last_i(&s_trk);
    bool due = s_fitH != s_trk.h || (now - s_fitMs >= FIT_EVERY_MS && last >= s_fitUpto + FIT_NEW_PTS);
    if (!due || ft_count(&s_trk) < FT_FIT_MIN_PTS) return;
    s_fitH = s_trk.h;
    s_fitMs = now;
    s_fitUpto = last;
    ft_fit_begin(s_fit, &s_trk, ft_at(&s_trk, ft_count(&s_trk) - 1)->kind, now);
}

void fox_track_want_fit(void)
{
    s_fitWant = millis();
    if (!s_fitWant) s_fitWant = 1;
}

bool fox_track_fit(ft_fitres_t *out)
{
    if (!s_on || !s_fitRes.ok || s_fitRes.h != s_trk.h) return false;
    *out = s_fitRes;
    return true;
}

const ft_track_t *fox_track_now(void) { return s_on ? &s_trk : nullptr; }

/* --------------------------------------------------------------- the service */
void fox_track_service(void)
{
    if (!s_ready) {
        ft_init(&s_trk, nullptr, 0);
        s_ready = true;
    }
    char key[KEY_N];
    uint8_t take = hunt_now(key, sizeof key);
    uint32_t now = millis();
    if (!key[0]) {                     /* no hunt: nothing taken, the ring kept should the same come back */
        if (s_on) {
            s_on = false;
            s_take = 0;
            drop_acc();
        }
        if (s_fit) {                   /* a fit's memory back (it starts again if the hunt does) */
            heap_caps_free(s_fit);
            s_fit = nullptr;
        }
        return;
    }
    if (!s_on || strcmp(key, s_key)) {
        if (strcmp(key, s_key) || !s_trk.h) {   /* a new target or source: a new hunt */
            snprintf(s_key, sizeof s_key, "%s", key);
            fresh_track();
        }
        s_on = true;
        drop_acc();
        s_secMs = now;
        s_posTaken = s_posOk = false;
        s_take = take;
        return;
    }
    s_take = take;
    if (!s_posTaken && now - s_secMs >= POS_AT_MS) {
        s_posTaken = true;
        s_posOk = take_fix(&s_pos);
    }
    uint32_t el = now - s_secMs;
    if (el >= 1000) {                  /* the second is over: a point, or a second with no fix */
        ft_acc_t a;
        portENTER_CRITICAL(&s_mux);
        a = s_acc;
        memset(&s_acc, 0, sizeof s_acc);
        portEXIT_CRITICAL(&s_mux);
        if (a.n) {
            if (!s_posOk) s_posOk = take_fix(&s_pos);   /* none half way (or a long pass missed it): now */
            ft_close(&s_trk, &a, s_secMs, s_posOk ? &s_pos : nullptr);
        }
        s_secMs += el - el % 1000;     /* a pass that took longer: its readings in this one point */
        s_posTaken = s_posOk = false;
    }
    fit_service(now);
}

/* ------------------------------------------------------------------ console */
static bool usage(void)
{
    Serial.println("ERR usage: fox track [since <i>|clear]");
    return true;
}

bool fox_track_console(const String &rest)
{
    if (!s_ready) {
        ft_init(&s_trk, nullptr, 0);
        s_ready = true;
    }
    String a = rest;
    a.trim();
    char line[256];
    if (a == "clear") {                /* the ring emptied, a new id: the app starts its copy again */
        fresh_track();
        rb_list_begin("fox track");    /* a page of the old one still going on this link: dropped */
        rb_list_end_line("OK fox track clear");
        return true;
    }
    uint32_t since = 0;
    if (a.length()) {                  /* since <i> */
        int sp = a.indexOf(' ');
        String w = sp < 0 ? a : a.substring(0, sp), v = sp < 0 ? String("") : a.substring(sp + 1);
        v.trim();
        if (w != "since" || !v.length() || v.length() > 10) return usage();
        for (unsigned k = 0; k < v.length(); ++k)
            if (!isdigit((unsigned char)v.c_str()[k])) return usage();
        unsigned long long x = strtoull(v.c_str(), nullptr, 10);
        if (x > 0xffffffffULL) return usage();
        since = (uint32_t)x;
    }
    rb_list_begin("fox track");
    if (!s_on) {
        ft_fmt_ok(line, sizeof line, 0, 0, 0, false, 0);
        rb_list_end_line(line);
        return true;
    }
    int first = 0;
    bool more = false;
    int c = ft_after(&s_trk, since, FT_PAGE_MAX, &first, &more);
    uint32_t now = millis(), last = ft_last_i(&s_trk);
    for (int k = 0; k < c; ++k) {
        const ft_pt_t *p = ft_at(&s_trk, first + k);
        ft_fmt_pt(line, sizeof line, s_trk.h, p, now);
        rb_list_printf("%s", line);
        last = p->i;
    }
    ft_fmt_ok(line, sizeof line, s_trk.h, c, last, more, s_trk.nofix);
    rb_list_end_line(line);
    return true;
}

void fox_track_est_line(void)
{
    fox_track_want_fit();              /* asked for: worked out from now on, a while */
    char line[400];
    ft_fitres_t f;
    bool fit = fox_track_fit(&f);
    int n = ft_fmt_est(line, sizeof line, s_on ? &s_trk : nullptr, fit ? &f : nullptr, millis());
    if (n > 0) Serial.write((const uint8_t *)line, (size_t)n);
}
