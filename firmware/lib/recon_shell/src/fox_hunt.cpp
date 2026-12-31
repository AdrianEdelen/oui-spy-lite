/**
 * fox_hunt.cpp - FOXHUNTER on the Recon's screen (fox_hunt.h).
 *
 * One way through a hunt: the list of devices nearby while nothing is hunted;
 * tap one and it is hunted, the live sweep open at once (turn, face the
 * strongest); WALK locks that bearing and the walk view shows the signal,
 * CLOSER / FARTHER and whether you still face it; SWEEP (or back) sweeps
 * again from there; STOP ends the hunt, back to the list. The view follows
 * the target wherever it is set (this screen, the phone, USB), so the screen
 * always says plainly what is hunted.
 *
 * Everything is drawn in ui_screen() and only what changed is sent: the
 * sweep's chart five times a second, the walk's two halves and buttons when
 * they changed, a device in the list when its signal did. The theme's two
 * colours: the accent for frames and lines, the title colour for names;
 * white data, dim what is secondary; red only for LOST; the line where you
 * face neon green (the user's).
 *
 * MAP (on SWEEP and WALK): the hunt on the map, DASH's MAP as this screen's
 * page (app_dash.cpp dash_embed_map_layer) with the fox track over it
 * (fox_map.cpp); back (BACK, a swipe right, the header, USR1) to the view it
 * came from, the sweep running on under it.
 */
#include "fox_hunt.h"

#include <Arduino.h>
#include <Preferences.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "feedback.h"
#include "fox_feel_core.h"
#include "fox_probe.h"
#include "fox_sweep.h"
#include "fox_track.h"
#include "haptic.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "imu.h"
#include "launcher.h"
#include "link_proto.h"
#include "piezo_voice.h"
#include "rb_gps.h"
#include "rb_modectl.h"
#include "ui_kit.h"
#include "ui_pages.h"
#include "ui_bar.h"

extern bool fox_running(void) __attribute__((weak));
extern bool rbmesh_buzzer_on(void) __attribute__((weak));
/* fox_map.cpp: the fox track's layer on the map */
int fox_map_frame(double *lat, double *lon, int max);
void fox_map_draw(void);

enum { V_LIST, V_SWEEP, V_WALK, V_MAP };

static bool s_on;
static int s_view;
static void (*s_back)(void);
static int s_sel = -1;                      /* the button the hardware buttons picked, -1 none */
static uint32_t s_drawMs;

static bool running(void) { return fox_running && fox_running(); }

/* Another radio's hunt (fox_hunt_open_src), else Foxhunter's own. */
static const fox_src_t *s_src;
static int s_srcKind;                       /* its radio on the fox track: FT_FPV, FT_SDR */
static int s_srcRssi;
static uint32_t s_srcMs;                    /* when its last reading came, 0 none yet */
static bool s_srcBeep;                      /* BEEP for another radio's hunt (Foxhunter's is its buzzer): off, VIBE buzzes */
static uint32_t s_srcBeepMs;

/* Whom the views hunt: Foxhunter's target (its MAC, or a probe hunt's key: fox_probe.h
 * fox_hunt_id), or the other radio's name ("" none). */
static void target(char t[18])
{
    t[0] = 0;
    if (s_src) { s_src->what(t, 18); if (!t[0]) strlcpy(t, s_src->app, 18); }
    else if (running()) fox_hunt_id(t);
}
/* Foxhunter hunts a network's probe requests (fox_probe.h), not a device by its MAC. */
static bool probe_hunt(void) { return !s_src && running() && fox_probe_on(); }
/* The hunt's signal (0 never heard) and how long ago; heard in the last 5 s. */
static int hunt_signal(uint32_t *ago)
{
    if (!s_src) return fox_signal(ago);
    if (ago) *ago = s_srcMs ? millis() - s_srcMs : 0;
    return s_srcMs ? s_srcRssi : 0;
}
static bool hunt_tracking(void) { return s_src ? s_srcMs && millis() - s_srcMs < 5000 : fox_tracking(); }
static bool hunt_beep(void) { return s_src ? s_srcBeep : running() && fox_buzzer(); }
static void hunt_beep_set(bool on)
{
    if (s_src) s_srcBeep = on;
    else if (running()) fox_set_buzzer(on);
}
static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
    return h;
}
static uint32_t fnvs(uint32_t h, const char *s) { return fnv(h, s, strlen(s) + 1); }

/* ------------------------------------------------------- the devices heard */
/* BLE: the fox mode's own scan (fox_nearby), heard in the last 30 s. Wi-Fi 2.4 and 5 GHz and
 * 802.15.4 (Zigbee): the C5's survey (c5_coscan.cpp, its DEV lines: fox_hunt_c5_dev), which names a
 * device at most once a minute, so those heard in the last 90 s. */
enum { FK_BLE, FK_W24, FK_W5, FK_ZB };
static const char *const k_kindName[] = { "BLE", "WIFI 2.4", "WIFI 5G", "ZIGBEE" };
#define NEAR_N 24
#define C5N_N  48
#define LIST_N (NEAR_N + C5N_N)
static RbFoxNear *s_near;                   /* PSRAM: the latest fox_nearby, strongest first */
static int s_nearN;
static uint32_t s_nearMs;
typedef struct {
    char mac[18];
    char name[33];                          /* the SSID (all 32 of it); 802.15.4: its PAN */
    int8_t rssi;
    uint8_t kind, ch;
    uint32_t ms;                            /* when it was last heard, 0 an empty slot */
} C5Near;
static C5Near *s_c5;                        /* PSRAM: the C5's, filled as its lines come (its task) */
static portMUX_TYPE s_c5Mux = portMUX_INITIALIZER_UNLOCKED;
static C5Near *s_c5v;                       /* PSRAM: those heard lately, copied for the screen each second */
static int s_c5vN;

static void near_refresh(bool now)
{
    if (!now && millis() - s_nearMs < 1000) return;
    s_nearMs = millis();
    if (!s_near) s_near = (RbFoxNear *)heap_caps_calloc(NEAR_N, sizeof(RbFoxNear), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_nearN = s_near && running() ? fox_nearby(s_near, NEAR_N, 30000) : 0;
    if (!s_c5v) s_c5v = (C5Near *)heap_caps_calloc(C5N_N, sizeof(C5Near), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_c5vN = 0;
    if (!s_c5v || !s_c5 || !running()) return;
    uint32_t t = millis();
    portENTER_CRITICAL(&s_c5Mux);
    for (int i = 0; i < C5N_N; ++i)
        if (s_c5[i].ms && t - s_c5[i].ms <= 90000) s_c5v[s_c5vN++] = s_c5[i];
    portEXIT_CRITICAL(&s_c5Mux);
}

/* A device heard lately, BLE or the C5's: its name ("" none), signal and kind. */
typedef struct {
    const char *name;
    int rssi;
    uint8_t kind;
} NearV;
static bool near_v(const char *mac, NearV *v)
{
    for (int i = 0; i < s_nearN; ++i)
        if (!strcasecmp(s_near[i].mac, mac)) {
            *v = { s_near[i].name, s_near[i].rssi, FK_BLE };
            return true;
        }
    for (int i = 0; i < s_c5vN; ++i)
        if (!strcasecmp(s_c5v[i].mac, mac)) {
            *v = { s_c5v[i].name, s_c5v[i].rssi, s_c5v[i].kind };
            return true;
        }
    return false;
}

/* ------------------------------------------------ the C5's lines (its task) */
/* A JSON field's value in a DEV line (not NUL-terminated: n bytes). */
static const char *jval(const char *s, int n, const char *key)
{
    char k[12];
    int kl = snprintf(k, sizeof k, "\"%s\":", key);
    for (int i = 0; i + kl <= n; ++i)
        if (s[i] == '"' && !memcmp(s + i, k, kl)) return s + i + kl;
    return NULL;
}
static bool jstr(const char *s, int n, const char *key, char *o, size_t on)
{
    const char *v = jval(s, n, key), *e = s + n;
    if (!v || v >= e || *v != '"') return false;
    size_t i = 0;
    for (++v; v < e && *v != '"'; ++v) {
        if (*v == '\\' && v + 1 < e) ++v;
        if (i + 1 < on) o[i++] = *v;
    }
    o[i] = 0;
    return true;
}
static bool jint(const char *s, int n, const char *key, int *o)
{
    const char *v = jval(s, n, key);
    if (!v || v >= s + n) return false;
    *o = atoi(v);
    return true;
}

static void c5_put(const char *mac, const char *name, int rssi, uint8_t kind, uint8_t ch)
{
    if (!s_c5) {
        s_c5 = (C5Near *)heap_caps_calloc(C5N_N, sizeof(C5Near), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_c5) return;
    }
    uint32_t now = millis();
    portENTER_CRITICAL(&s_c5Mux);
    int slot = -1, old = 0;
    for (int i = 0; i < C5N_N; ++i) {
        if (s_c5[i].ms && !strcmp(s_c5[i].mac, mac)) { slot = i; break; }
        if (!s_c5[i].ms || (s_c5[old].ms && (int32_t)(s_c5[i].ms - s_c5[old].ms) < 0)) old = i;   /* an empty slot, else the longest silent */
    }
    if (slot < 0) {
        slot = old;
        memset(&s_c5[slot], 0, sizeof s_c5[slot]);
        strlcpy(s_c5[slot].mac, mac, sizeof s_c5[slot].mac);
    }
    C5Near &e = s_c5[slot];
    if (name && name[0]) strlcpy(e.name, name, sizeof e.name);
    e.rssi = (int8_t)(rssi < -127 ? -127 : rssi > 0 ? 0 : rssi);
    e.kind = kind;
    if (ch) e.ch = ch;
    e.ms = now ? now : 1;
    portEXIT_CRITICAL(&s_c5Mux);
}

void fox_hunt_c5_dev(const char *s, int n)
{
    if (!running() || !s || n <= 0) return;
    char t[6], mac[24], name[33] = "";
    int rssi = 0, ch = 0;
    if (!jstr(s, n, "t", t, sizeof t) || !jstr(s, n, "mac", mac, sizeof mac) || !jint(s, n, "rssi", &rssi)) return;
    if (strlen(mac) != 17) return;
    jint(s, n, "ch", &ch);
    for (char *p = mac; *p; ++p) *p = (char)toupper((unsigned char)*p);
    uint8_t k;
    if (!strcmp(t, "wifi")) {
        char band[6] = "", kind[12] = "";
        jstr(s, n, "band", band, sizeof band);
        jstr(s, n, "kind", kind, sizeof kind);
        bool random = mac[1] == '2' || mac[1] == '6' || mac[1] == 'A' || mac[1] == 'E';
        if (!strcmp(kind, "probe") && random) return;   /* a phone's probe: its address changes, nothing to hunt */
        jstr(s, n, "ssid", name, sizeof name);
        k = !strcmp(band, "5g") || ch > 14 ? FK_W5 : FK_W24;
    } else if (!strcmp(t, "154")) {
        char pan[8] = "";
        if (jstr(s, n, "pan", pan, sizeof pan) && pan[0] && strcmp(pan, "FFFF")) snprintf(name, sizeof name, "PAN %s", pan);
        k = FK_ZB;
    } else {
        return;                                 /* BLE: the fox mode's own scan has it */
    }
    c5_put(mac, name, rssi, k, (uint8_t)(ch > 0 && ch < 256 ? ch : 0));
}

/* -------------------------------------------- hunting one of the C5's devices */
/* While the target is a device the C5 heard, the C5 listens for it alone (c5_coscan.cpp: its PCAP
 * role, frame headers only): on its channel for Wi-Fi, across 802.15.4's for Zigbee, and its frames
 * are the hunt's signal (fox_feed), as adverts are for BLE. A target the C5 has not placed (typed
 * in, or after a restart: the survey names a device once a minute) that the S3's own BLE scan does
 * not hear either is looked for: the C5 on every band, every frame's sender held against it; its
 * first frame gives its band and channel. Not heard for 20 s, it is looked for so again. */
#define FK_UNKNOWN 0xff
static char s_fmac[18];                     /* the target the C5 is listening for, "" none */
static uint8_t s_fkind = FK_UNKNOWN, s_fch;
static uint32_t s_fSince, s_fHeard;         /* when the hunt began; when its frame or line came last */

bool fox_hunt_on(void)
{
    char t[18] = "";
    if (running()) fox_target(t);
    return t[0] || fox_probe_on();
}

bool fox_hunt_c5_focus(uint8_t *bands, uint8_t *lock)
{
    char t[18] = "";
    if (running()) fox_target(t);
    bool found = false;
    uint8_t kind = 0, ch = 0;
    uint32_t heard = 0;
    if (t[0] && s_c5) {
        portENTER_CRITICAL(&s_c5Mux);
        for (int i = 0; i < C5N_N; ++i)
            if (s_c5[i].ms && !strcmp(s_c5[i].mac, t)) {
                found = true;
                kind = s_c5[i].kind;
                ch = s_c5[i].ch;
                heard = s_c5[i].ms;
                break;
            }
        portEXIT_CRITICAL(&s_c5Mux);
    }
    uint32_t now = millis();
    if (!t[0]) { s_fmac[0] = 0; return false; }
    if (strcmp(t, s_fmac)) {                    /* a new target */
        strlcpy(s_fmac, t, sizeof s_fmac);
        s_fSince = now;
        s_fHeard = 0;
        s_fkind = FK_UNKNOWN;
        s_fch = 0;
    }
    if (found) {                                /* the survey's word on it: kind and channel */
        s_fkind = kind;
        if (ch) s_fch = ch;
        if ((int32_t)(heard - s_fHeard) > 0) s_fHeard = heard;
    }
    bool fresh = s_fHeard && now - s_fHeard < 20000;
    if (s_fkind != FK_UNKNOWN && s_fkind != FK_BLE && (fresh || now - s_fSince < 20000)) {
        *bands = s_fkind == FK_ZB ? LINK_BAND_154 : s_fkind == FK_W5 ? LINK_BAND_5G : LINK_BAND_2G;
        *lock = s_fkind == FK_ZB ? 0 : s_fch;
        return true;
    }
    if (fox_tracking()) return false;           /* heard, and not by the C5: BLE, the S3's own scan */
    *bands = LINK_BAND_ALL;                     /* not placed, or lost: looked for on every band */
    *lock = 0;
    return true;
}

/* An 802.15.4 frame's sender as the S3's tables hold it: the extended source (the MAC header's,
 * else the Zigbee NWK header's IEEE source), OUI and last three bytes, as the C5's DEV lines do. */
static bool zb_src6(const uint8_t *d, int len, uint8_t m[6])
{
    if (len < 3) return false;
    uint16_t fc = d[0] | (d[1] << 8);
    int type = fc & 7, dm = (fc >> 10) & 3, sm = (fc >> 14) & 3;
    bool comp = fc & 0x40, sec = fc & 0x08;
    int o = 3, q = -1;
    if (dm) { if (o + 2 > len) return false; o += 2; o += dm == 3 ? 8 : 2; }
    if (sm) {
        if (!comp) { if (o + 2 > len) return false; o += 2; }
        if (sm == 3) {
            if (o + 8 > len) return false;
            q = o;
        } else {
            o += 2;
        }
    }
    if (q < 0) {                                /* Zigbee NWK: frame control, dst16, src16, radius, seq, [dst IEEE], [src IEEE] */
        if (o > len || type != 1 || sec || o + 8 > len) return false;
        uint16_t nfc = d[o] | (d[o + 1] << 8);
        if (((nfc >> 2) & 0xf) < 2) return false;
        q = o + 8;
        if (nfc & 0x0800) q += 8;
        if (!(nfc & 0x1000) || q + 8 > len) return false;
    }
    uint8_t e[8];
    for (int i = 0; i < 8; ++i) e[i] = d[q + 7 - i];   /* little endian on air */
    m[0] = e[0]; m[1] = e[1]; m[2] = e[2]; m[3] = e[5]; m[4] = e[6]; m[5] = e[7];
    return true;
}

void fox_hunt_c5_frame(uint8_t phy, uint8_t ch, int8_t rssi, const uint8_t *d, uint16_t len)
{
    if (!s_fmac[0] || !d) return;
    uint8_t m[6];
    if (phy == LINK_PHY_WIFI) {
        if (len < 16 || ((d[0] >> 2) & 3) == 1) return;   /* a control frame: no sender to go by */
        memcpy(m, d + 10, 6);                           /* address 2: who sent it */
    } else if (!zb_src6(d, len, m)) {
        return;
    }
    char mac[18];
    snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
    if (strcmp(mac, s_fmac)) return;
    s_fkind = phy == LINK_PHY_WIFI ? (ch > 14 ? FK_W5 : FK_W24) : FK_ZB;   /* found (or moved): its band and channel */
    if (phy == LINK_PHY_WIFI) s_fch = ch;
    s_fHeard = millis();
    if (fox_feed(mac, rssi)) fox_track_feed(phy == LINK_PHY_WIFI ? FT_WIFI : FT_ZIGBEE, rssi);   /* counted: on the track too */
}

static void upper(char *o, size_t n, const char *s)
{
    size_t i = 0;
    for (; s[i] && i + 1 < n; ++i) o[i] = (char)toupper((unsigned char)s[i]);
    o[i] = 0;
}

/* ------------------------------------------------- history, VIBE (service) */
#define HIST_N 90                           /* 250 ms apart: 22 s (CLOSER / FARTHER reads the last 4 s) */
static int8_t *s_hist;                      /* PSRAM; -128: not heard in that quarter second */
static int s_histHead, s_histN;
static uint32_t s_histMs, s_histVer;
static char s_histTgt[18];                  /* whose: a new target starts again */
static int8_t s_vibe = -1;                  /* VIBE, NVS recon-ui/foxvibe (on unless turned off); -1 not read yet */
static uint32_t s_pulseMs;
static bool s_feel;                         /* the spin sweep felt and shown now (feel_tick): WALK's buzz waits */

static bool vibe_on(void)
{
    if (s_vibe < 0) {
        Preferences p;
        s_vibe = 0;
        if (p.begin("recon-ui", true)) {
            s_vibe = p.getBool("foxvibe", true) ? 1 : 0;   /* a key of its own: on for a board that had it off */
            p.end();
        }
    }
    return s_vibe == 1;
}

static void vibe_set(bool on)
{
    s_vibe = on ? 1 : 0;
    Preferences p;
    if (p.begin("recon-ui", false)) {
        p.putBool("foxvibe", on);
        p.end();
    }
}

/* The hunt felt, not heard (VIBE, on unless turned off; BEEP, the beeps, off unless turned on):
 * faster as the signal gets stronger, 1.5 s apart at -95 dBm, 0.15 s at -35. The level is
 * SETTINGS > VIBRATE's, MED while that is off (VIBE is the hunt's own switch). Not while the spin
 * sweep holds the motor (feel_tick): its hum and pulses say it there, and once its hold lapses
 * (300 ms after the sweep last said it, whatever stopped saying it) these come back. */
static void vibe_pulse(uint32_t now)
{
    if (haptic_holding() || !vibe_on() || !hunt_tracking()) return;
    uint32_t ago;
    int r = hunt_signal(&ago);
    if (!r || ago > 2000) return;
    int rr = r < -95 ? -95 : r > -35 ? -35 : r;
    uint32_t every = 150 + (uint32_t)(-35 - rr) * 1350 / 60;
    if (now - s_pulseMs < every) return;
    s_pulseMs = now;
    haptic_pulse_at(haptic_level() ? haptic_level() : HAPTIC_MED, 45);
}

/* On it: the hunt hears its target after 5 s or more without it (the first time, or back in range)
 * and one chime says so (shell_chime_on_it), at most one every 30 s for the same target. Only
 * while BEEP is off: with BEEP on, its beeps say it (Foxhunter's own three, the first time). None
 * with SETTINGS > BUZZER muted. */
static bool s_onIt;                         /* heard, as of the last pass */
static uint32_t s_onItMs;                   /* the last chime for this target, 0 none */

static void on_it(uint32_t now)
{
    bool t = hunt_tracking();
    if (t && !s_onIt && (!s_onItMs || now - s_onItMs >= 30000)) {
        s_onItMs = now ? now : 1;
        if (!hunt_beep() && (!rbmesh_buzzer_on || rbmesh_buzzer_on())) shell_chime_on_it();
    }
    s_onIt = t;
}

static void on_it_reset(void)               /* a new target, or none: its first reading chimes */
{
    s_onIt = false;
    s_onItMs = 0;
}

/* ------------------------------------------------- the spin sweep felt (fox_feel_core.h) */
/* While the SWEEP view hunts (its sweep running, or done with a bearing; the target heard in the last
 * 5 s; the screen on), the motor beats, slower and weaker to faster and stronger with the signal where
 * the Recon points (hold_core.h: a hum all the time before), and pulses instead while it points at the strongest spot (haptic.h haptic_hold: VIBE off or
 * SETTINGS > VIBRATE OFF, no motor; the level its ceiling), and the lights show the same
 * (feedback.h feedback_hunt). Worked out every FEEL_MS; it stops at once with the view, the sweep,
 * the hunt or the screen, and if nothing says it any more the hold (300 ms) and the lights' word
 * (500 ms) run out by themselves. A detection's buzz and flash still take over, and it comes back after. */
#define FEEL_MS 40
static bool s_feelSpot;
static int s_feelLevel;
static uint32_t s_feelMs;

static void feel_stop(void)
{
    if (!s_feel) return;
    s_feel = false;
    s_feelSpot = false;
    haptic_hold_stop();
    feedback_hunt(-1, false);
}

static void feel_tick(uint32_t now)
{
    if (s_view != V_SWEEP || !shell_screen_on() || !hunt_tracking()) {
        feel_stop();
        return;
    }
    if (s_feel && now - s_feelMs < FEEL_MS) return;
    s_feelMs = now;
    fsw_result_t r;
    fsw_result(&r);
    if (r.state != FSW_SWEEP && !(r.state == FSW_DONE && r.fix)) {   /* nothing swept, or done with no bearing */
        feel_stop();
        return;
    }
    int8_t sm[FSW_BINS];
    fsw_smooth(sm);
    uint32_t ago = 0;
    int rssi = hunt_signal(&ago);
    ff_in_t in = { sm, r.rel, r.fix, r.floor, r.peak, rssi, ago };
    int level = ff_level(&in);
    if (level < 0) level = s_feel ? s_feelLevel : 0;   /* nothing to go by just now: as it was */
    s_feelSpot = ff_spot(s_feel && s_feelSpot, r.fix, r.turned, r.turn);
    s_feelLevel = level;
    s_feel = true;
    haptic_hold((uint8_t)level, s_feelSpot, vibe_on());
    feedback_hunt(level, s_feelSpot);
}

/* Another radio's hunt: its readings into the sweep and the history, its beeps while BEEP is on
 * (faster as it grows, like Foxhunter's buzzer) and VIBE's pulses. */
static void src_service(uint32_t now)
{
    int r;
    for (int k = 0; k < 8 && s_src->sample && s_src->sample(&r); ++k) {
        if (r >= 0) r = -1;
        if (r < -127) r = -127;
        s_srcRssi = r;
        s_srcMs = now ? now : 1;
        fsw_sample(r);                      /* its sweep's own (fox_sweep_sample is Foxhunter's) */
        fox_track_feed(s_srcKind, r);
    }
    if (s_srcBeep && hunt_tracking() && now - s_srcMs < 2000 && !piezo_voice_busy()) {
        int rr = s_srcRssi < -95 ? -95 : s_srcRssi > -35 ? -35 : s_srcRssi;
        uint32_t every = 150 + (uint32_t)(-35 - rr) * 1350 / 60;
        if (now - s_srcBeepMs >= every) {
            s_srcBeepMs = now;
            shell_beep(2000 + (uint32_t)(rr + 95) * 100 / 3, 25);   /* 2 kHz far, the piezo's 4 kHz close */
        }
    }
}

bool fox_hunt_beeps(void) { return running() && fox_buzzer(); }

void fox_hunt_service(void)
{
    if (s_src) {
        if (!s_on) return;
        uint32_t now = millis();
        src_service(now);
        vibe_pulse(now);
        on_it(now);
        if (now - s_histMs < 250) return;
        s_histMs = now;
        if (!s_hist) s_hist = (int8_t *)heap_caps_malloc(HIST_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_hist) return;
        uint32_t ago;
        int r = hunt_signal(&ago);
        s_hist[s_histHead] = r && ago < 1000 ? (int8_t)(r < -127 ? -127 : r) : -128;
        s_histHead = (s_histHead + 1) % HIST_N;
        if (s_histN < HIST_N) s_histN++;
        s_histVer++;
        return;
    }
    if (!running()) {
        feel_stop();                            /* Foxhunter stopped: the sweep's hum and lights at once */
        if (s_hist) { heap_caps_free(s_hist); s_hist = NULL; }
        s_histN = s_histHead = 0;
        s_histTgt[0] = 0;
        on_it_reset();
        if (s_near && !s_on) { heap_caps_free(s_near); s_near = NULL; s_nearN = 0; }
        return;
    }
    uint32_t now = millis();
    char t[18];
    fox_hunt_id(t);                             /* a MAC, or a probe hunt's key */
    if (strcasecmp(t, s_histTgt)) {
        strlcpy(s_histTgt, t, sizeof s_histTgt);
        s_histN = s_histHead = 0;
        s_histVer++;
        on_it_reset();
    }
    vibe_pulse(now);
    on_it(now);
    if (now - s_histMs < 250) return;
    s_histMs = now;
    if (!s_hist) s_hist = (int8_t *)heap_caps_malloc(HIST_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_hist) return;
    uint32_t ago;
    int r = fox_signal(&ago);
    int8_t v = t[0] && r && ago < 1000 ? (int8_t)(r < -127 ? -127 : r) : -128;
    s_hist[s_histHead] = v;
    s_histHead = (s_histHead + 1) % HIST_N;
    if (s_histN < HIST_N) s_histN++;
    s_histVer++;
}

/* +1 CLOSER, -1 FARTHER, 0 neither: the last 2 s against the 2 s before, 3 dB apart, each with
 * four adverts heard at least. */
static int trend(void)
{
    if (!s_hist || s_histN < 16) return 0;
    int a = 0, na = 0, b = 0, nb = 0;
    for (int k = 0; k < 16; ++k) {
        int8_t v = s_hist[(s_histHead - 1 - k + 2 * HIST_N) % HIST_N];
        if (v == -128) continue;
        if (k < 8) { a += v; na++; }
        else { b += v; nb++; }
    }
    if (na < 4 || nb < 4) return 0;
    float d = (float)a / na - (float)b / nb;
    return d >= 3.0f ? 1 : d <= -3.0f ? -1 : 0;
}

/* A signal's shade in the theme: strong the title colour, middling the accent, weak dim. */
static uint16_t tone(int r) { return r >= -60 ? C_TITLE : r >= -80 ? C_ACCENT : C_DIM; }

/* The hunt heard, not in the last 5 s: LOST and how long, in red; in a probe hunt, whose readings
 * come seconds apart (a device asks again on its next scan), the last one's age in white. */
static void lost_text(char *o, size_t n, uint32_t secs, uint16_t *col)
{
    bool probe = probe_hunt();
    snprintf(o, n, probe ? "%luS AGO" : "LOST %luS", (unsigned long)secs);
    *col = probe ? C_WHITE : C_RED;
}

/* ================================================================= header */
static uint32_t s_hdrHash;
/* The list's filter (a swipe up for the next, down for the one before), and its devices. */
enum { FF_ALL, FF_W24, FF_BLE, FF_ZB, FF_W5, FF_N };
static const char *const k_filtName[FF_N] = { "ALL", "WIFI 2.4", "BLE", "ZIGBEE", "WIFI 5G" };
static int s_filter;
static int s_fn;                            /* the list's devices that pass it */

/* A probe hunt's header (SWEEP, WALK): the network's name whole, at size 2 as every header is
 * (fp_screen: printable ASCII as it is, its case kept, any other character '?'), with "PROBES FOR"
 * where there is room: after FOXHUNTER and the page, after FOXHUNTER alone, in FOXHUNTER's place;
 * then "PROBES" and the name; the longest names (30 to 32) alone in the row, which holds 34. */
static void probe_header(ui_canvas_t *c, bool force)
{
    fp_name_t pn;
    char nm[FP_SHOW_MAX], r[48];
    fox_probe_name(&pn);
    fp_screen(nm, sizeof nm, pn.b, pn.n);
    const char *page = s_view == V_WALK ? "WALK" : "SWEEP";
    static const struct { const char *app; bool page, pre; } k[] = {
        { "FOXHUNTER", true, true }, { "FOXHUNTER", false, true }, { "PROBES FOR", false, false },
        { "PROBES", false, false }, { "", false, false },
    };
    const char *app = "", *pg = "";
    for (const auto &e : k) {
        const char *p = e.page ? page : "";
        int x = UI_SAFE_X + shell_text_w(e.app, 2) + 10 + (p[0] ? shell_text_w(p, 2) + 10 : 0);
        snprintf(r, sizeof r, "%s%s", e.pre ? "PROBES FOR " : "", nm);
        if (shell_text_w(r, 2) <= LCD_W - UI_SAFE_X - x - 6) {   /* ui_header's room: whole, never cut */
            app = e.app;
            pg = p;
            break;
        }
    }
    uint32_t h = fnvs(fnvs(fnvs(2166136261u, app), pg), r);
    if (!force && h == s_hdrHash) return;
    s_hdrHash = h;
    ui_header(c, app, pg, r, C_TITLE);
    ui_push(0, 0, LCD_W, UI_HDR_H);
}

/* The list: how many are nearby. SWEEP and WALK: whose signal it is (its name, else its MAC; a
 * probe hunt's network: probe_header). */
static void hunt_header(ui_canvas_t *c, bool force)
{
    char n[40] = "";                            /* an SSID whole (32) */
    uint16_t col = C_DIM;
    if (s_view != V_LIST && probe_hunt()) {
        probe_header(c, force);
        return;
    }
    if (s_view == V_LIST) {
        snprintf(n, sizeof n, "%s %d", k_filtName[s_filter], s_fn);   /* the filter (a swipe up or down), how many */
        col = s_filter ? C_TITLE : C_DIM;
    } else if (s_src) {                         /* another radio's hunt: whom, as it names it */
        s_src->what(n, sizeof n);
        col = C_TITLE;
    } else if (s_view == V_SWEEP || s_view == V_WALK) {
        char t[18];
        target(t);
        NearV e;
        if (t[0] && near_v(t, &e) && e.name[0]) upper(n, sizeof n, e.name);
        else snprintf(n, sizeof n, "%s", t);
        col = C_TITLE;
    }
    const char *page = s_view == V_LIST ? "TAP TO HUNT" : s_view == V_WALK ? "WALK" : "SWEEP";
    /* a name is never cut: too long beside the page's word, it goes without the word; too long
     * even then (an SSID can be 32), the MAC (17) instead */
    const char *app = s_src ? s_src->app : "FOXHUNTER";
    const int room0 = LCD_W - 2 * UI_SAFE_X - shell_text_w(app, 2) - 10 - 6;
    if (s_view != V_LIST && shell_text_w(n, 2) > room0 - shell_text_w(page, 2) - 10) {
        if (shell_text_w(n, 2) <= room0) page = "";
        else if (!s_src) target(n);
    }
    uint32_t h = fnvs(fnvs(fnvs(2166136261u, app), page), n);
    if (!force && h == s_hdrHash) return;
    s_hdrHash = h;
    ui_header(c, app, page, n, col);
    ui_push(0, 0, LCD_W, UI_HDR_H);
}

/* ================================================================== layout */
/* WALK's block (the signal on the left, the course on the right) and its five buttons, all above
 * the bottom bar. */
#define B_X    4
#define B_Y    (UI_HDR_H + 3)               /* 21 */
#define B_W    (LCD_W - 8)
#define B_H    82                           /* to 102 */
#define G_X    126                          /* the right-hand column */
#define BT_Y   (B_Y + B_H + 4)              /* 107: the five buttons */
#define BT_H   (UI_BODY_H - BT_Y)           /* 40: they end where the body does */
#define BT_N   5
#define BT_GAP 4
#define BT_W   ((B_W - (BT_N - 1) * BT_GAP) / BT_N)   /* 59 */
/* SWEEP's four blocks: STOP, BEST SIGNAL, WALK, MAP */
#define SB_N   4
#define SB_W   ((B_W - (SB_N - 1) * BT_GAP) / SB_N)   /* 75 */

static void sweep_text(char *o, size_t n, uint16_t *col);
static void stop_hunt(void);
static void walk_go(void);
static void map_open(void);

/* MAP's block: the map; NO GPS (dim) while there is no fix to put the track on. */
static void map_button(ui_canvas_t *c, int x, int y, int w, int h, int st)
{
    double la, lo;
    float acc;
    bool fix = gpsFix(la, lo, acc);
    ui_button(c, x, y, w, h, st, "MAP", C_TITLE, fix ? NULL : "NO GPS", C_DIM);
}

/* =================================================================== LIST */
/* The devices heard lately, six a page, 2 x 3 of 154 x 40: a device's name (else its kind) and
 * signal on top, its whole MAC under them. Their places are kept from when the list opened,
 * strongest first then (s_list): a new device goes at the end, a signal updates in place, so a
 * button never moves under a finger. After the devices, TYPE A MAC. A swipe left or right turns
 * the page (right on the first: back); up or down, the filter: ALL, WIFI 2.4, BLE, ZIGBEE,
 * WIFI 5G, round again (the header names it and how many pass). */
#define P_COLS 2
#define P_ROWS 3
#define P_PER  (P_COLS * P_ROWS)
#define P_W    154
#define P_H    40
#define P_GAP  4                            /* between the columns */
#define P_VGAP 3                            /* between the rows: the third ends where the body does (146) */
#define P_X0   4
#define P_Y0   (UI_HDR_H + 3)
static char (*s_list)[18];                  /* PSRAM: LIST_N addresses */
static uint8_t s_listKind[LIST_N];
static int16_t s_fidx[LIST_N];              /* the filter's: places in s_list */
static int s_listN, s_listPage;
static uint32_t s_listHash[P_PER];
static int s_listPages;
static bool s_ldrag;                        /* a finger on the list: a swipe when it lifts */
static int s_lx0, s_ly0, s_lx, s_ly;

static bool filter_has(uint8_t kind)
{
    switch (s_filter) {
    case FF_W24: return kind == FK_W24;
    case FF_BLE: return kind == FK_BLE;
    case FF_ZB: return kind == FK_ZB;
    case FF_W5: return kind == FK_W5;
    default: return true;
    }
}

static void list_filter(void)
{
    s_fn = 0;
    for (int i = 0; i < s_listN; ++i)
        if (filter_has(s_listKind[i])) s_fidx[s_fn++] = (int16_t)i;
}

/* The devices heard that the list has not yet, strongest first, at its end. */
static void list_grow(void)
{
    if (!s_list) s_list = (char (*)[18])heap_caps_calloc(LIST_N, 18, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_list) return;
    struct { const char *mac; int rssi; uint8_t kind; } add[LIST_N];
    int na = 0;
    auto have = [&](const char *mac) {
        for (int j = 0; j < s_listN; ++j) if (!strcasecmp(s_list[j], mac)) return true;
        return false;
    };
    for (int i = 0; i < s_nearN && na < LIST_N; ++i)
        if (!have(s_near[i].mac)) add[na++] = { s_near[i].mac, s_near[i].rssi, FK_BLE };
    for (int i = 0; i < s_c5vN && na < LIST_N; ++i)
        if (!have(s_c5v[i].mac)) add[na++] = { s_c5v[i].mac, s_c5v[i].rssi, s_c5v[i].kind };
    for (int i = 1; i < na; ++i)                  /* strongest first among the new */
        for (int j = i; j > 0 && add[j].rssi > add[j - 1].rssi; --j) {
            auto t = add[j];
            add[j] = add[j - 1];
            add[j - 1] = t;
        }
    for (int i = 0; i < na && s_listN < LIST_N; ++i) {
        strlcpy(s_list[s_listN], add[i].mac, sizeof s_list[0]);
        s_listKind[s_listN++] = add[i].kind;
    }
    list_filter();
}

static int list_count(void) { return s_fn + 1; }           /* the devices that pass, TYPE A MAC */
static int list_pages(void) { return (list_count() + P_PER - 1) / P_PER; }

static void list_rect(int k, int *x, int *y)
{
    *x = P_X0 + (k % P_COLS) * (P_W + P_GAP);
    *y = P_Y0 + (k / P_COLS) * (P_H + P_VGAP);
}

/* What place k of the page holds: 0 empty, 1 a device (*dev its place in s_list), 2 TYPE A MAC. */
static int list_what(int k, int *dev)
{
    int i = s_listPage * P_PER + k;
    *dev = -1;
    if (i < s_fn) { *dev = s_fidx[i]; return 1; }
    if (i == s_fn) return 2;
    return 0;
}

/* A name in at most max lines w wide at size 2: broken between words (ui_wrap), else, for a word
 * longer than a line (an SSID with no spaces), where the line is full; 0 when even that needs more
 * lines (no name of 32 characters does in three). */
static int wrap_name(const char *t, int w, char lines[][UI_WRAP_LEN], int max)
{
    int n = ui_wrap(t, 2, w, lines, max);
    if (n) return n;
    int per = (w + 2) / 8;                      /* characters a line holds: shell_text_w(n, 2) = 8n - 2 */
    if (per < 1) per = 1;
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    int len = (int)strlen(t), need = (len + per - 1) / per;
    if (!len || need > max) return 0;
    for (int i = 0; i < need; ++i) {
        int k = len - i * per < per ? len - i * per : per;
        memcpy(lines[i], t + i * per, k);
        lines[i][k] = 0;
    }
    return need;
}

static uint32_t list_draw_one(ui_canvas_t *c, int k, bool draw)
{
    int dev, what = list_what(k, &dev);
    int st = k == s_sel ? UI_SEL : UI_NORMAL;
    uint32_t h = fnv(fnv(2166136261u, &what, sizeof what), &st, sizeof st);
    char name[40] = "", rs[8] = "";           /* an SSID whole (32) */
    bool gone = false;
    if (what == 1) {
        NearV e;
        gone = !near_v(s_list[dev], &e);
        if (!gone) {
            upper(name, sizeof name, e.name);
            snprintf(rs, sizeof rs, "%d", e.rssi);
        } else {
            snprintf(rs, sizeof rs, "--");
        }
        h = fnvs(fnvs(fnvs(h, s_list[dev]), name), rs);
    }
    if (!draw) return h | 1;
    int x, y;
    list_rect(k, &x, &y);
    uc_fill(c, x, y, P_W, P_H, C_BLACK);
    if (what == 0) return h | 1;
    if (what == 2) {
        ui_button(c, x, y, P_W, P_H, st, "TYPE A MAC", C_TITLE, NULL, 0);
        return h | 1;
    }
    ui_button_block(c, x, y, P_W, P_H, st);
    /* the name (else its kind, dim) and the signal on top, the MAC whole under them; a name too long
     * for the top line takes two, the MAC a third */
    const int ix = x + 6, iw = P_W - 12;
    int rw = shell_text_w(rs, 2), nw = iw - rw - 8;
    char lines[3][UI_WRAP_LEN];
    const char *nm = name[0] ? name : k_kindName[s_listKind[dev] < 4 ? s_listKind[dev] : 0];
    int nl = wrap_name(nm, nw, lines, 2);
    bool mac = true;
    if (!nl) {                                  /* too long for two (a long SSID): three, and no MAC (SWEEP shows it) */
        nl = wrap_name(nm, nw, lines, 3);
        mac = false;
    }
    int rows = nl + (mac ? 1 : 0);
    int pitch = rows >= 3 ? 12 : 15, ty = y + (P_H - ((rows - 1) * pitch + 11)) / 2 + 1;
    uint16_t ncol = gone ? C_DIM : name[0] ? C_TITLE : C_DIM;
    /* every line held to the button: nothing is drawn over its neighbours */
    for (int i = 0; i < nl; ++i) uc_text_w(c, ix, ty + i * pitch, lines[i], 2, ncol, nw);
    uc_text_r(c, ix + iw, ty, rs, 2, gone ? C_DIM : C_WHITE);
    if (mac) uc_text_w(c, ix, ty + nl * pitch, s_list[dev], 2, gone ? C_DIM : C_WHITE, iw);
    return h | 1;
}

static void list_draw(bool force)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    near_refresh(false);
    list_grow();
    int np = list_pages();
    if (s_listPage >= np) s_listPage = np - 1;
    if (force || np != s_listPages) {
        uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
        s_hdrHash = 0;
        hunt_header(c, true);
        for (int k = 0; k < P_PER; ++k) s_listHash[k] = list_draw_one(c, k, true);
        if (!s_fn) {                            /* nothing (of this kind) heard yet: what it is doing */
            int x, y;
            char t[32];
            if (s_listN && s_filter) snprintf(t, sizeof t, "NO %s HEARD YET", k_filtName[s_filter]);
            else snprintf(t, sizeof t, "LISTENING FOR DEVICES");
            list_rect(2, &x, &y);
            ui_text_box(c, P_X0, y, LCD_W - 2 * P_X0, 2 * P_H + P_VGAP, t, 2, C_DIM);
        }
        ui_bar_dots(np, s_listPage);
        s_listPages = np;
        ui_push_all();
        return;
    }
    hunt_header(c, false);
    /* three a pass at most (a button is about 5 ms to send): the rest on the next, a quarter
     * second on, so the shell loop's pass stays short and no button press is lost */
    for (int k = 0, sent = 0; k < P_PER && sent < 3; ++k) {
        uint32_t h = list_draw_one(c, k, false);
        if (h == s_listHash[k]) continue;
        s_listHash[k] = h;
        list_draw_one(c, k, true);
        int x, y;
        list_rect(k, &x, &y);
        ui_push(x, y, P_W, P_H);
        sent++;
    }
}

static void list_open(void)
{
    near_refresh(true);
    s_listN = 0;
    list_grow();                                /* the order as it is now, strongest first */
    s_listPage = 0;
    s_ldrag = false;
    list_draw(true);
}

/* A swipe up (+1) or down (-1): the next filter, or the one before, from its first page. */
static void filter_step(int d)
{
    s_filter = (s_filter + d + FF_N) % FF_N;
    list_filter();
    s_listPage = 0;
    s_sel = -1;
    shell_beep(1400, 15);
    list_draw(true);
}

/* ================================================================== SWEEP */
/* The live sweep (fox_sweep.h fsw_start_live): it starts as the view opens (a device tapped in the
 * list opens here) and runs until WALK or STOP. A flat chart of the target's signal against heading (0..360 deg from the way the Recon
 * faced as it started, left to right; bars = the recent mean per 5 deg, the white line = smoothed,
 * the title colour = the lobe within 3 dB). Where you face now: the pink caret under the axis and a
 * neon green line the chart's full height; the best direction: a dotted line in the title colour.
 * Both lines are drawn first, so the signal is always drawn over them, never hidden. Under it:
 * STOP (ends the hunt: back to the list), BEST SIGNAL (which way to turn to face it, ON IT within
 * 5 deg) and WALK: dim while you turn, lit (with a beep or a buzz when BEEP or VIBE is on) once you
 * face the peak within 15 deg; a tap on it then walks. CONTINUOUS (the setting's default) sweeps
 * turn after turn until STOP or WALK; ONE TURN ends after a full turn and holds what it found. */
#define SW_PY  UI_GY0                       /* the chart's block, a read-out: 21 .. 80 */
#define SW_PH  60
#define SW_X   16                           /* chart: 72 bins x 4 px */
#define SW_W   (FSW_BINS * 4)
#define SW_Y   (SW_PY + 2)
#define SW_H   (SW_PH - 4)
#define SW_AXY (SW_PY + SW_PH + 1)          /* heading mark and labels */
#define SW_BY  (SW_AXY + 17)                /* the four blocks: 99 .. 146, two lines of size 2 under a label */
#define SW_BH  (UI_BODY_H - SW_BY)
#define SW_RANGE 40                         /* dB shown, down from the top */
#define FACE_DEG 15                         /* facing the peak within this: WALK lights up */

static bool facing_peak(const fsw_result_t &r) { return r.fix && r.state != FSW_IDLE && fabsf(r.turn) <= FACE_DEG; }

static int sw_x(float deg) { return SW_X + (int)lroundf(deg / 360.0f * SW_W); }

static void sweep_text(char *o, size_t n, uint16_t *col)
{
    fsw_result_t r;
    fsw_result(&r);
    *col = C_WHITE;
    if (!r.imu) { snprintf(o, n, "NO IMU"); *col = C_DIM; }
    else if (r.state == FSW_SWEEP) { snprintf(o, n, "LIVE"); *col = C_ACCENT; }
    else if (r.fix) snprintf(o, n, "%03.0f%s", r.north ? r.true_bearing : r.bearing, r.north ? "T" : "");
    else snprintf(o, n, "SPIN");
}

void fox_hunt_sweep_text(char *o, size_t n, uint16_t *col) { sweep_text(o, n, col); }

/* Which way to turn to face the best signal: "ON IT" within 5 deg, else "R 20" / "L 135". */
static void turn_text(char *o, size_t n, float turn)
{
    int d = (int)lroundf(turn);
    if (abs(d) <= 5) snprintf(o, n, "ON IT");
    else snprintf(o, n, "%s %d", d > 0 ? "R" : "L", abs(d));
}

/* Which way to tilt to face the best height (fox_sweep.h's height bins): "UP 20", "DOWN 10", or
 * "" within 7 deg (level with it) or with no height yet. */
#define TILT_DEG 7
static void tilt_text(char *o, size_t n, const fsw_result_t &r)
{
    o[0] = 0;
    if (!r.efix) return;
    int d = (int)lroundf(r.tilt);
    if (abs(d) > TILT_DEG) snprintf(o, n, "%s %d", d > 0 ? "UP" : "DOWN", abs(d));
}

static void sweep_draw(void)
{
    ui_canvas_t *c = ui_screen();
    fsw_result_t r;
    fsw_result(&r);
    int8_t b[FSW_BINS], sm[FSW_BINS];
    fsw_bins(b);
    fsw_smooth(sm);
    char t[18];
    target(t);

    uc_fill(c, UI_EDGE, UI_GY0, LCD_W - 2 * UI_EDGE, UI_BODY_H - UI_GY0, C_BLACK);
    ui_block(c, UI_EDGE, SW_PY, LCD_W - 2 * UI_EDGE, SW_PH, UI_NORMAL);
    bool hint = !r.imu || !t[0] || (r.state == FSW_SWEEP && !r.n) || r.state == FSW_IDLE;
    for (int q = 1; q < 4 && !hint; ++q)        /* 90 / 180 / 270; not through a hint's words */
        for (int y = SW_Y; y < SW_Y + SW_H; y += 4) uc_fill(c, sw_x(q * 90.0f), y, 1, 2, C_DARK);
    /* the lines first, the signal over them: the best direction dotted, where you face solid white */
    if (r.imu && r.fix && r.state != FSW_IDLE) {
        int bx = sw_x(r.bearing);
        for (int y = SW_Y; y < SW_Y + SW_H; y += 6) uc_fill(c, bx, y, 2, 3, C_TITLE);
    }
    if (r.imu && r.state != FSW_IDLE) uc_fill(c, sw_x(r.rel) - 1, SW_Y, 2, SW_H, C_WHITE);

    int top = -127;
    for (int i = 0; i < FSW_BINS; ++i) if (b[i] != FSW_EMPTY && b[i] > top) top = b[i];
    if (top == -127) top = -40;
    top += 2;
    int bot = top - SW_RANGE;
    if (!r.imu) {
        uc_text_c(c, SW_X, SW_W, SW_Y + (SW_H - 15) / 2, "NO IMU", 3, C_RED);
    } else if (!t[0]) {
        ui_text_box(c, SW_X + 6, SW_Y + 4, SW_W - 12, SW_H - 8,
                    "NOTHING TO SWEEP FOR: TAP A DEVICE IN THE LIST TO HUNT IT FIRST", 2, C_TITLE);
    } else if (r.state == FSW_SWEEP && !r.n) {
        ui_text_box(c, SW_X + 6, SW_Y + 4, SW_W - 12, SW_H - 8,
                    fsw_one_turn() ? "TURN ONCE, SLOWLY, YAGI AHEAD. FACE THE STRONGEST: WALK LIGHTS UP"
                                   : "TURN SLOWLY, YAGI AHEAD. FACE THE STRONGEST: WALK LIGHTS UP", 2, C_DIM);
    } else if (r.state == FSW_IDLE) {
        ui_text_box(c, SW_X + 6, SW_Y + 4, SW_W - 12, SW_H - 8, "STARTING", 2, C_DIM);
    } else {
        int cur = (int)lroundf(r.rel / FSW_BIN_DEG) % FSW_BINS;
        int pk = -127;
        for (int i = 0; i < FSW_BINS; ++i) if (sm[i] != FSW_EMPTY && sm[i] > pk) pk = sm[i];
        for (int i = 0; i < FSW_BINS; ++i) {
            if (b[i] == FSW_EMPTY) continue;
            int v = b[i] < bot ? bot : b[i];
            int h = (v - bot) * SW_H / SW_RANGE;
            if (h < 2) h = 2;
            uint16_t col = r.state == FSW_SWEEP && i == cur ? C_WHITE
                         : r.fix && sm[i] >= pk - 3 ? C_TITLE : C_ACCENT;
            uc_fill(c, SW_X + i * 4, SW_Y + SW_H - h, 3, h, col);
        }
        int px = -1, py = 0;                    /* the smoothed line, broken at gaps */
        for (int i = 0; i <= FSW_BINS; ++i) {
            int k = i % FSW_BINS;
            if (sm[k] == FSW_EMPTY) { px = -1; continue; }
            int v = sm[k] < bot ? bot : sm[k];
            int x = SW_X + i * 4 + 1, y = SW_Y + SW_H - (v - bot) * SW_H / SW_RANGE;
            if (px >= 0) uc_line(c, px, py, x, y, 1, C_WHITE);
            px = x;
            py = y;
        }
    }
    /* axis: degrees, and where you face now (the pink caret) */
    uc_fill(c, SW_X - 2, SW_AXY, SW_W + 4, 16, C_BLACK);
    static const char *const k_lab[] = { "0", "90", "180", "270", "360" };
    for (int q = 0; q <= 4; ++q) {
        int x = sw_x(q * 90.0f), w = shell_text_w(k_lab[q], 2);
        uc_text(c, q == 0 ? x : q == 4 ? x - w : x - w / 2, SW_AXY + 5, k_lab[q], 2, C_DIM);
    }
    if (r.imu && r.state != FSW_IDLE) {
        int hx = sw_x(r.rel);
        uc_line(c, hx - 4, SW_AXY + 7, hx, SW_AXY + 1, 2, C_CYAN);
        uc_line(c, hx, SW_AXY + 1, hx + 4, SW_AXY + 7, 2, C_CYAN);
    }

    /* the blocks: WALK's buttons' columns, drawn as the menus' buttons */
    char v1[24];
    bool live = r.state == FSW_SWEEP;
    int x0 = B_X;
    uc_fill(c, x0, SW_BY, SB_W, SW_BH, C_BLACK);
    ui_button(c, x0, SW_BY, SB_W, SW_BH, UI_NORMAL, "STOP", C_TITLE, "HUNT", C_WHITE);

    x0 += SB_W + BT_GAP;
    uc_fill(c, x0, SW_BY, SB_W, SW_BH, C_BLACK);
    float a = fabsf(r.rate);
    if (live && a > 60) {
        ui_button(c, x0, SW_BY, SB_W, SW_BH, UI_ARMED, "SLOWER", C_YELLOW, "TURN", C_YELLOW);
    } else if (r.fix && r.state != FSW_IDLE) {
        bool on = facing_peak(r);
        turn_text(v1, sizeof v1, r.turn);
        if (on) {                               /* facing it: the height, once tilting has found one */
            char tt[16];
            tilt_text(tt, sizeof tt, r);
            if (tt[0]) strlcpy(v1, tt, sizeof v1);
        }
        ui_button(c, x0, SW_BY, SB_W, SW_BH, on ? UI_LIVE : UI_OFF, "BEST SIGNAL", C_DIM, v1, on ? C_ACCENT : C_WHITE);
    } else {
        ui_button(c, x0, SW_BY, SB_W, SW_BH, UI_OFF, "BEST SIGNAL", C_DIM, "-", C_DIM);
    }

    x0 += SB_W + BT_GAP;
    uc_fill(c, x0, SW_BY, SB_W, SW_BH, C_BLACK);
    if (facing_peak(r))                         /* lit: the one moment it walks */
        ui_button(c, x0, SW_BY, SB_W, SW_BH, UI_LIVE, "WALK", C_TITLE, "GO", C_ACCENT);
    else
        ui_button(c, x0, SW_BY, SB_W, SW_BH, UI_OFF, "WALK", C_DIM, r.fix ? "FACE PEAK" : "TURN FIRST", C_DIM);

    x0 += SB_W + BT_GAP;
    uc_fill(c, x0, SW_BY, SB_W, SW_BH, C_BLACK);
    map_button(c, x0, SW_BY, SB_W, SW_BH, UI_NORMAL);
}

static void sweep_push(void) { ui_push(0, UI_GY0, LCD_W, UI_BODY_H - UI_GY0); }

static void sweep_draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    s_hdrHash = 0;
    hunt_header(c, true);
    sweep_draw();
    ui_push_all();
}

/* =================================================================== WALK */
/* The bearing the live sweep found, locked (fsw_lock): walk that way. The block: the signal large,
 * CLOSER / FARTHER, the best heard on this walk; on the right whether you still face the locked
 * bearing (ON COURSE, or which way to turn and how far) and a strip of the 180 deg in front of you:
 * the pink caret is where you face, the neon green line the locked bearing; turn until they meet.
 * Under it: STOP (ends the hunt), SWEEP (a new live sweep from here; back does the same), BEEP,
 * VIBE, MAP (the hunt on the map). */
#define WS_X   G_X                          /* the strip: -90 .. +90 deg around where you face */
#define WS_W   180
#define WS_Y   (B_Y + 38)
#define WS_H   (B_H - 38 - 6)
static int s_walkBest = -128;
static uint32_t s_walkLeftHash, s_walkRightHash, s_walkBtnHash[BT_N];
static bool s_walkLive;                     /* the block lit (the target heard) as last drawn */

static void walk_left(ui_canvas_t *c, bool force, bool track)
{
    char t[18];
    target(t);
    uint32_t ago = 0;
    int r = t[0] ? hunt_signal(&ago) : 0;
    int tr = track ? trend() : 0;
    if (track && r && r > s_walkBest) s_walkBest = r;
    uint32_t secs = ago / 1000;
    uint32_t h = fnv(fnv(fnv(fnv(2166136261u, &r, sizeof r), &tr, sizeof tr), &secs, sizeof secs), &s_walkBest, sizeof s_walkBest);
    if (!force && h == s_walkLeftHash) return;
    s_walkLeftHash = h;
    /* 3 px in: the lit block's 2 px frame and its rounded corners stay as they are */
    const int x = B_X + 3, y = B_Y + 3, w = G_X - 6 - x, hgt = B_H - 6;
    uc_fill(c, x, y, w, hgt, ui_block_bg(track ? UI_LIVE : UI_NORMAL));
    /* Foxhunter's in dBm; another radio's in dB on its own scale (FPV's carrier, the SDR's height
     * over its floor), the readings having been put 100 dB under to share the sweep */
    const int off = s_src ? 100 : 0;
    const char *unit = s_src ? "DB" : "DBM";
    char num[8];
    if (r) snprintf(num, sizeof num, "%d", r + off);
    else snprintf(num, sizeof num, "--");
    const int lw = G_X - 10 - (B_X + 8);
    int ns = ui_fit(num, lw - 27, 6);
    uc_text(c, B_X + 8, B_Y + 6, num, ns, !r || !track ? C_DIM : tone(r));
    uc_text(c, B_X + 8 + shell_text_w(num, ns) + 5, B_Y + 6 + 5 * ns - 10, unit, 2, C_DIM);
    char line[24];
    uint16_t lcol;
    if (!r) { snprintf(line, sizeof line, "LISTENING"); lcol = C_DIM; }
    else if (!track) lost_text(line, sizeof line, secs, &lcol);
    else if (tr > 0) { snprintf(line, sizeof line, "CLOSER"); lcol = C_TITLE; }
    else if (tr < 0) { snprintf(line, sizeof line, "FARTHER"); lcol = C_ACCENT; }
    else { snprintf(line, sizeof line, "STEADY"); lcol = C_WHITE; }
    int ls = ui_fit(line, tr ? lw - 20 : lw, 3);
    if (ls < 2) ls = 2;
    uc_text(c, B_X + 8, B_Y + 39, line, ls, lcol);
    if (tr) ui_chevron(c, B_X + 8 + shell_text_w(line, ls) + 13, B_Y + 39 + 5 * ls / 2, tr > 0 ? 2 : 3, 4, lcol);
    if (s_walkBest != -128) {
        snprintf(line, sizeof line, "BEST %d", s_walkBest + off);
        uc_text(c, B_X + 8, B_Y + B_H - 17, line, 2, C_DIM);
    }
    ui_push(x, y, w, hgt);
}

static void walk_right(ui_canvas_t *c, bool force, bool track)
{
    fsw_result_t r;
    fsw_result(&r);
    int turn = r.fix ? (int)lroundf(r.turn) : 999;
    char tilt[16];
    tilt_text(tilt, sizeof tilt, r);
    uint32_t h = fnvs(fnv(2166136261u, &turn, sizeof turn), tilt);
    if (!force && h == s_walkRightHash) return;
    s_walkRightHash = h;
    const int x = G_X - 4, y = B_Y + 3, w = B_X + B_W - 3 - x, hgt = B_H - 6;   /* 3 px in, as the left */
    uc_fill(c, x, y, w, hgt, ui_block_bg(track ? UI_LIVE : UI_NORMAL));
    /* the course, in words */
    char line[24];
    uint16_t col;
    if (!r.imu) { snprintf(line, sizeof line, "NO IMU"); col = C_DIM; }
    else if (!r.fix) { snprintf(line, sizeof line, "NO BEARING"); col = C_DIM; }
    else if (abs(turn) <= FACE_DEG) { snprintf(line, sizeof line, "ON COURSE"); col = C_TITLE; }
    else { snprintf(line, sizeof line, "TURN %s %d", turn > 0 ? "RIGHT" : "LEFT", abs(turn)); col = C_ACCENT; }
    int ls = ui_fit(line, WS_W, 3);
    uc_text(c, G_X, B_Y + 7, line, ls < 2 ? 2 : ls, col);
    if (tilt[0]) {                              /* the height: which way to tilt to face it */
        char tl[24];
        snprintf(tl, sizeof tl, "TILT %s", tilt);
        uc_text(c, G_X, B_Y + 24, tl, 2, C_ACCENT);
    }
    /* the strip, a rounded read-out: the line where the locked bearing is in the theme's title
     * colour, the caret where you face in its accent; its ends are +-90 deg, the 45s dotted inside */
    ui_block(c, WS_X, WS_Y, WS_W, WS_H, UI_NORMAL);
    for (int q = -1; q <= 1; ++q) {                    /* every 45 deg */
        int tx = WS_X + WS_W / 2 + q * WS_W / 4;
        for (int yy = WS_Y + 2; yy < WS_Y + WS_H - 2; yy += 4) uc_fill(c, tx, yy, 1, 2, C_DARK);
    }
    if (r.fix) {
        int d = turn < -90 ? -90 : turn > 90 ? 90 : turn;
        int gx = WS_X + WS_W / 2 + d * (WS_W / 2) / 90;
        gx = gx < WS_X + 3 ? WS_X + 3 : gx > WS_X + WS_W - 4 ? WS_X + WS_W - 4 : gx;   /* inside the frame */
        uc_fill(c, gx - 1, WS_Y + 2, 3, WS_H - 4, C_TITLE);
        if (abs(turn) > 90) ui_chevron(c, turn > 0 ? WS_X + WS_W - 8 : WS_X + 8, WS_Y + WS_H / 2, turn > 0 ? 1 : 0, 5, C_TITLE);
    }
    int cx = WS_X + WS_W / 2, cy = WS_Y + WS_H - 3;
    uc_line(c, cx - 6, cy, cx, cy - 8, 2, C_CYAN);
    uc_line(c, cx, cy - 8, cx + 6, cy, 2, C_CYAN);
    ui_push(x, y, w, hgt);
}

static void walk_button(int k, const char **label, char *v, size_t vn, bool *lit)
{
    *lit = false;
    switch (k) {
    case 0:
        *label = "STOP";                    /* the hunt: back to the list */
        snprintf(v, vn, "HUNT");
        break;
    case 1:
        *label = "SWEEP";                   /* a new live sweep from here */
        snprintf(v, vn, "AGAIN");
        break;
    case 2:
        *label = "BEEP";
        *lit = hunt_beep();
        snprintf(v, vn, "%s", *lit ? "ON" : "OFF");
        break;
    case 3:
        *label = "VIBE";
        *lit = vibe_on();
        snprintf(v, vn, "%s", *lit ? "ON" : "OFF");
        break;
    default:
        *label = "MAP";                     /* the hunt on the map */
        v[0] = 0;
        break;
    }
}

static void walk_draw(bool force)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    char t[18];
    target(t);
    bool track = t[0] && hunt_tracking();
    if (track != s_walkLive) force = true;              /* the block's tint changes: all of it */
    if (force) {
        uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
        ui_push_all();
        s_hdrHash = s_walkLeftHash = s_walkRightHash = 0;
        memset(s_walkBtnHash, 0, sizeof s_walkBtnHash);
        ui_block(c, B_X, B_Y, B_W, B_H, track ? UI_LIVE : UI_NORMAL);
        ui_push(B_X, B_Y, B_W, B_H);
        s_walkLive = track;
    }
    hunt_header(c, force);
    walk_left(c, force, track);
    walk_right(c, force, track);
    for (int k = 0; k < BT_N; ++k) {
        const char *label;
        char v[16];
        bool lit;
        walk_button(k, &label, v, sizeof v, &lit);
        int st = k == s_sel ? UI_SEL : lit ? UI_LIVE : UI_NORMAL;
        uint32_t h = fnv(fnvs(fnvs(2166136261u, label), v), &st, sizeof st);
        if (k == BT_N - 1) {                    /* MAP: NO GPS while there is no fix */
            double la, lo;
            float acc;
            bool fix = gpsFix(la, lo, acc);
            h = fnv(h, &fix, sizeof fix);
        }
        if (!force && h == s_walkBtnHash[k]) continue;
        s_walkBtnHash[k] = h;
        int x = B_X + k * (BT_W + BT_GAP);
        uc_fill(c, x, BT_Y, BT_W, BT_H, C_BLACK);
        if (k == BT_N - 1) map_button(c, x, BT_Y, BT_W, BT_H, st);
        else ui_button(c, x, BT_Y, BT_W, BT_H, st, label, C_TITLE, v, lit ? C_ACCENT : !strcmp(v, "OFF") ? C_DIM : C_WHITE);
        ui_push(x, BT_Y, BT_W, BT_H);
    }
}

/* ==================================================================== MAP */
/* The hunt on the map: DASH's MAP as this screen's page (dash_embed_map_layer), the fox track over
 * it (fox_map.cpp: the track by its signal, the hot spot, the sweeps' bearings and where they
 * cross, the fit), the hunt's signal in the header. Its own drag, zoom and blocks; its last block
 * BACK, a swipe right, a pull down from the top, a tap on the header or USR1 go back to the view it
 * came from. */
static int s_mapFrom = V_WALK;

static void map_status(char *o, size_t n, uint16_t *col)
{
    uint32_t ago = 0;
    int r = hunt_signal(&ago);
    if (!r) {
        snprintf(o, n, "LISTENING");
        *col = C_DIM;
    } else if (!hunt_tracking()) {
        lost_text(o, n, ago / 1000, col);
    } else {
        if (s_src) snprintf(o, n, "%d DB", r + 100);   /* another radio's, on its own scale (WALK's) */
        else snprintf(o, n, "%d DBM", r);
        *col = tone(r);
    }
}

static const dash_layer_t k_mapLayer = { fox_map_frame, fox_map_draw, map_status, "BACK" };

static void map_open(void)
{
    s_mapFrom = s_view == V_SWEEP ? V_SWEEP : V_WALK;
    feel_stop();                                /* the sweep runs on under the map, unfelt */
    s_view = V_MAP;
    s_sel = -1;
    s_ldrag = false;
    shell_beep(1600, 20);
    fox_track_want_fit();                       /* the map shows the fit: worked out while it is up */
    dash_embed_map_layer(s_src ? s_src->app : "FOXHUNTER", &k_mapLayer);
}

/* Back to the view the map came from, as it was (the walk's best kept, the sweep running on). */
static void map_back(void)
{
    dash_embed_close();
    shell_beep(900, 20);
    s_view = s_mapFrom;
    s_sel = -1;
    shell_drag_area(0, 0, 0, 0);
    if (s_view == V_SWEEP) {
        if (fsw_state() != FSW_SWEEP) {
            fsw_result_t r;
            fsw_result(&r);
            if (!r.fix) fsw_start_live();
        }
        sweep_draw_all();
    } else {
        walk_draw(true);
    }
}

/* ================================================================ the app */
bool fox_hunt_has(const char *id) { return !strcmp(id, "foxhunter"); }

static char s_tgtShown[18];                 /* the target the sweep or walk on screen is for */
static bool s_wasFacing;                    /* WALK was lit at the last look */

/* The view for the target as it is: the list while nothing is hunted, else the live sweep (the
 * walk view straight away on a board with no IMU: no sweep, the signal all the same). */
static int view_for_target(void)
{
    char t[18];
    target(t);
    return !t[0] ? V_LIST : imu_ok() ? V_SWEEP : V_WALK;
}

static void show(int view)
{
    if (s_view == V_MAP) dash_embed_close();    /* the map gives the screen back */
    if (view != V_SWEEP) feel_stop();           /* only the sweep is felt */
    s_view = view;
    s_sel = -1;
    s_wasFacing = false;
    target(s_tgtShown);
    /* the list's grid is a drag area: its swipes up and down (filters) and left and right (pages)
     * are this screen's (the shell's own swipe down would go home); taps still come as taps */
    s_ldrag = false;
    if (view == V_LIST) shell_drag_area(0, P_Y0, LCD_W, UI_BODY_H - P_Y0);
    else shell_drag_area(0, 0, 0, 0);
    if (view == V_LIST) {
        list_open();
    } else if (view == V_SWEEP) {
        if (fsw_state() != FSW_SWEEP) fsw_start_live();  /* the sweep runs as the view opens */
        sweep_draw_all();
    } else {
        s_walkBest = -128;
        walk_draw(true);
    }
}

void fox_hunt_open(void (*back)(void), bool sweep)
{
    (void)sweep;                                /* a hunt opens on its sweep either way */
    if (s_src) { s_src = NULL; fsw_set_owner(NULL); fsw_clear(); }   /* Foxhunter's own again */
    s_back = back;
    s_on = true;
    near_refresh(true);
    show(view_for_target());
}

void fox_hunt_open_src(const fox_src_t *src, void (*back)(void))
{
    if (!src) return;
    if (s_on) fox_hunt_close();
    s_src = src;
    s_srcKind = !strcmp(src->app, "SDR") ? FT_SDR : FT_FPV;
    s_srcMs = 0;
    s_srcRssi = 0;
    s_histN = s_histHead = 0;
    s_histVer++;
    on_it_reset();
    char t[18];
    target(t);
    fsw_set_owner(t);                           /* the sweeps are this hunt's now */
    fsw_clear();
    s_back = back;
    s_on = true;
    shell_beep(1800, 60);
    show(view_for_target());
}

bool fox_hunt_active(void) { return s_on; }

/* fox_track.cpp: another radio's hunt while its views are up, by its name ("FPV R6 5843") and its
 * radio; Foxhunter's own hunt is the track's otherwise. */
bool fox_hunt_src_key(char *out, size_t n, int *kind)
{
    if (!s_on || !s_src || !n) return false;
    char w[24];
    w[0] = 0;
    s_src->what(w, sizeof w);
    snprintf(out, n, "%s %s", s_src->app, w);
    *kind = s_srcKind;
    return true;
}

void fox_hunt_redraw(void)
{
    if (!s_on) return;
    if (ui_kb_active()) { ui_kb_redraw(); return; }
    if (s_view == V_MAP) { dash_embed_redraw(); return; }
    if (s_view == V_LIST) list_draw(true);
    else if (s_view == V_SWEEP) sweep_draw_all();
    else walk_draw(true);
}

void fox_hunt_close(void)
{
    if (!s_on) return;
    feel_stop();                                /* the screen closes: the sweep's hum and lights at once */
    if (ui_kb_active()) ui_kb_abort();
    if (s_view == V_MAP) {
        dash_embed_close();
        s_view = s_mapFrom;
    }
    if (fsw_live()) fsw_stop();                 /* a live sweep is the view's: it ends with it */
    shell_drag_area(0, 0, 0, 0);
    s_ldrag = false;
    s_on = false;
    if (s_src) {                                /* another radio's hunt ends with its views */
        s_src = NULL;
        fsw_clear();
        fsw_set_owner(NULL);
    }
}

static void leave(void)
{
    fox_hunt_close();
    if (s_back) s_back();
}

/* A new live sweep from where the Recon faces now. */
static void sweep_again(void)
{
    shell_beep(1600, 20);
    fsw_clear();
    show(V_SWEEP);
}

/* A swipe right or the header: WALK back to the sweep; the sweep and the list's first page back to
 * the firmware's own screen (START / STOP). */
static void back_one(void)
{
    if (s_view == V_WALK && imu_ok()) {
        sweep_again();
        return;
    }
    shell_beep(900, 20);
    leave();
}

static void stop_hunt(void)
{
    if (s_src) {                                /* another radio's hunt: over, its app's screen again */
        shell_beep(900, 40);
        leave();
        return;
    }
    fox_set_target("");                         /* the mode keeps listening; nothing is hunted */
    fsw_clear();
    shell_beep(900, 40);
    show(V_LIST);
}

static void hunt_it(const char *mac)
{
    if (!fox_set_target(mac)) {
        shell_toast(running() ? "NOT A MAC ADDRESS" : "FOXHUNTER NOT RUNNING", C_RED, 1500);
        return;
    }
    shell_beep(1800, 60);
    fsw_clear();                                /* a new target: its own sweep */
    show(view_for_target());
}

/* WALK: the live sweep's bearing locked, the walk view up. */
static void walk_go(void)
{
    fsw_result_t r;
    fsw_result(&r);
    if (!facing_peak(r)) {                      /* WALK is dim: the sweep goes on */
        shell_toast(r.fix ? "FACE THE PEAK: WALK LIGHTS UP" : "TURN SLOWLY FIRST: NO BEARING YET", C_TITLE, 1500);
        return;
    }
    if (!fsw_lock()) return;
    shell_beep(1800, 60);
    show(V_WALK);
}

/* The list's swipes, from its drag area, decided as the finger lifts: up or down the filter, left
 * or right the page (as a swipe would be). */
static bool list_swipes(void)
{
    if (s_view != V_LIST) return false;
    int x0, y0, x, y;
    if (shell_drag(&x0, &y0, &x, &y)) {
        if (!s_ldrag) { s_ldrag = true; s_lx0 = x0; s_ly0 = y0; }
        s_lx = x;
        s_ly = y;
        return false;
    }
    if (!s_ldrag) return false;
    s_ldrag = false;
    int dx = s_lx - s_lx0, dy = s_ly - s_ly0;
    if (abs(dy) >= 40 && abs(dy) > abs(dx)) {
        filter_step(dy < 0 ? 1 : -1);
        return true;
    }
    if (abs(dx) >= 50 && abs(dx) > abs(dy)) {
        fox_hunt_touch(dx < 0 ? TOUCH_SWIPE_LEFT : TOUCH_SWIPE_RIGHT, s_lx, s_ly);
        return true;
    }
    return false;
}

void fox_hunt_tick(void)
{
    if (!s_on) return;
    feel_tick(millis());                        /* the sweep felt: every pass, at its own pace */
    if (ui_kb_active()) { s_ldrag = false; return; }
    if (s_view == V_MAP) {                      /* the map's own tick, every pass (its drag and glide) */
        char t[18];
        target(t);
        if (!s_src && strcasecmp(t, s_tgtShown)) {   /* set, changed or cleared elsewhere */
            fsw_clear();
            show(view_for_target());
            return;
        }
        fox_track_want_fit();
        dash_embed_tick();
        int sw = dash_embed_swipe();
        if (s_view == V_MAP && (sw == DASH_SW_RIGHT || sw == DASH_SW_LAST || sw == DASH_SW_DOWN)) map_back();   /* a pull down too */
        return;
    }
    if (list_swipes()) return;
    uint32_t now = millis();
    uint32_t every = s_view == V_SWEEP ? 200 : s_view == V_WALK ? 150 : 250;
    if (now - s_drawMs < every) return;
    s_drawMs = now;
    near_refresh(false);
    char t[18];
    target(t);
    if (!s_src && strcasecmp(t, s_tgtShown)) {  /* set, changed or cleared elsewhere (the phone, USB) */
        fsw_clear();
        show(view_for_target());
        return;
    }
    if (s_view == V_SWEEP) {                    /* the chart and heading, 5 a second */
        /* stopped from elsewhere (the phone's sweep, `fox sweep stop`) with no bearing found: this
         * view has no START, so it runs again; a sweep that found one stays, for WALK */
        if (fsw_state() != FSW_SWEEP) {
            fsw_result_t r;
            fsw_result(&r);
            if (!r.fix) fsw_start_live();
        }
        fsw_result_t fr;
        fsw_result(&fr);
        bool face = facing_peak(fr);
        if (face && !s_wasFacing) {             /* WALK just lit: a beep and a buzz, if they are on */
            if (hunt_beep()) shell_beep(RB_PIEZO_HZ, 60);
            /* the buzz only while the sweep is not felt: then its hum and its pulses on the spot say it */
            if (vibe_on() && !s_feel) haptic_pulse_at(haptic_level() ? haptic_level() : HAPTIC_MED, 80);
        }
        s_wasFacing = face;
        hunt_header(ui_screen(), false);
        sweep_draw();
        sweep_push();
    } else if (s_view == V_WALK) {              /* the course follows the turning */
        walk_draw(false);
    } else {
        list_draw(false);
    }
}

static void kb_mac_done(const char *text, bool ok)
{
    if (ok && text[0]) {
        if (fox_set_target(text)) {
            shell_beep(1800, 60);
            fsw_clear();
            show(view_for_target());
            return;
        }
        shell_toast("NOT A MAC ADDRESS", C_RED, 2000);
    }
    fox_hunt_redraw();
}

static void walk_press(int k)
{
    switch (k) {
    case 0:
        stop_hunt();
        return;
    case 1:
        if (!imu_ok()) { shell_toast("NO IMU ON THIS BOARD", C_RED, 1500); return; }
        sweep_again();
        return;
    case 2:
        if (!s_src && !running()) return;
        hunt_beep_set(!hunt_beep());
        shell_beep(hunt_beep() ? 1800 : 900, 30);
        break;
    case 3:
        vibe_set(!vibe_on());
        if (vibe_on()) haptic_pulse_at(haptic_level() ? haptic_level() : HAPTIC_MED, 150);
        shell_beep(vibe_on() ? 1800 : 900, 30);
        break;
    default:
        map_open();
        return;
    }
    walk_draw(false);
}

static void list_press(int k)
{
    int dev, what = list_what(k, &dev);
    if (what == 1) {
        hunt_it(s_list[dev]);
        return;
    }
    if (what == 2) {
        shell_beep(1600, 20);
        ui_kb_open("MAC TO HUNT", "", 17, kb_mac_done);
    }
}

static int walk_hit(int x, int y)
{
    if (y < BT_Y - BT_GAP / 2) return -1;       /* the block: nothing to press */
    int k = (x - B_X + BT_GAP / 2) / (BT_W + BT_GAP);
    return k < 0 ? 0 : k > BT_N - 1 ? BT_N - 1 : k;
}

static int list_hit(int x, int y)
{
    int col = (x - P_X0 + P_GAP / 2) / (P_W + P_GAP);
    col = col < 0 ? 0 : col > P_COLS - 1 ? P_COLS - 1 : col;
    int row = (y - P_Y0 + P_VGAP / 2) / (P_H + P_VGAP);
    row = row < 0 ? 0 : row > P_ROWS - 1 ? P_ROWS - 1 : row;   /* the bar's rows: the row above them */
    return row * P_COLS + col;
}

/* SWEEP's blocks, by column: 0 STOP (the hunt), 1 BEST SIGNAL (nothing to press), 2 WALK, 3 MAP. */
static void sweep_press(int col)
{
    if (col == 0) stop_hunt();
    else if (col == 2) walk_go();
    else if (col == 3) map_open();
}

bool fox_hunt_touch(touch_event_t ev, int x, int y)
{
    if (!s_on) return false;
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (s_view == V_MAP) {                      /* the map's own, but for back */
        if (ev == TOUCH_SWIPE_RIGHT || (ev == TOUCH_TAP && y < UI_HDR_H)) {
            map_back();
            return true;
        }
        if (ev == TOUCH_SWIPE_LEFT) return true;
        return dash_embed_touch(ev, x, y);
    }
    if (ev == TOUCH_SWIPE_RIGHT) {
        if (s_view == V_LIST && s_listPage > 0) {
            s_listPage--;
            s_sel = -1;
            list_draw(true);
        } else {
            back_one();
        }
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT) {
        if (s_view == V_LIST && s_listPage < list_pages() - 1) {
            s_listPage++;
            s_sel = -1;
            list_draw(true);
        }
        return true;
    }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    if (y < UI_HDR_H) {                         /* the header: back */
        back_one();
        return true;
    }
    if (s_view == V_SWEEP) {
        if (y >= SW_BY - UI_GY) {
            int col = (x - B_X + BT_GAP / 2) / (SB_W + BT_GAP);
            sweep_press(col < 0 ? 0 : col > SB_N - 1 ? SB_N - 1 : col);
        }
        return true;
    }
    if (s_view == V_WALK) {
        int k = walk_hit(x, y);
        if (k >= 0) walk_press(k);
        return true;
    }
    list_press(list_hit(x, y));
    return true;
}

bool fox_hunt_back(void)
{
    if (!s_on) return false;
    if (s_view == V_MAP) {
        if (!dash_embed_back()) map_back();     /* a card on the map first */
    } else {
        back_one();                             /* as a swipe right; the list's pages are one level */
    }
    return true;
}

bool fox_hunt_button(int btn)
{
    if (!s_on) return false;
    if (ui_kb_active()) return true;
    if (s_view == V_MAP) {                      /* USR1 back; USR2 the map's own */
        if (btn == 0) map_back();
        else dash_embed_button(btn);
        return true;
    }
    if (s_view == V_SWEEP) {
        /* USR1: WALK while it is lit (STOP is on the screen); USR2: back */
        if (btn != 0) { back_one(); return true; }
        walk_go();
        return true;
    }
    int n = s_view == V_LIST ? P_PER : BT_N;
    if (btn == 1) {                                /* USR2: the next button (the list: onto its next page) */
        int next = s_sel + 1, dev;
        if (s_view == V_LIST && (next >= n || !list_what(next, &dev))) {
            s_listPage = s_listPage + 1 < list_pages() ? s_listPage + 1 : 0;
            s_sel = 0;
            list_draw(true);
            return true;
        }
        s_sel = next >= n ? 0 : next;
        if (s_view == V_LIST) list_draw(false);
        else walk_draw(false);
        return true;
    }
    if (s_sel < 0) {                               /* USR1: the first press shows where the buttons are */
        s_sel = 0;
        if (s_view == V_LIST) list_draw(false);
        else walk_draw(false);
        return true;
    }
    if (s_view == V_LIST) list_press(s_sel);
    else walk_press(s_sel);
    return true;
}
