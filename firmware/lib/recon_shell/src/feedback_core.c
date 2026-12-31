/**
 * feedback_core.c - the looks, touches and detections of the Recon's lights and motor
 * (feedback_core.h).
 */
#include "feedback_core.h"

#include <string.h>

#include "det_kind.h"

/* The app's palette (shell.h, app lib/theme.dart): what each mode finds, in its colour. */
static const fx_rgb_t P_RID     = { 255, 61, 168 };   /* hot pink: Remote ID drones */
static const fx_rgb_t P_FPV     = { 255, 148, 71 };   /* orange: 5.8 GHz video */
static const fx_rgb_t P_ALPR    = { 255, 77, 94 };    /* red: Flock / ALPR cameras, alerts */
static const fx_rgb_t P_AXON    = { 255, 181, 71 };   /* amber: Axon body cams */
static const fx_rgb_t P_DET     = { 166, 240, 74 };   /* lime: a detector's match */
static const fx_rgb_t P_WIFI    = { 61, 255, 154 };   /* green: Wi-Fi, good */
static const fx_rgb_t P_BLE     = { 77, 163, 255 };   /* blue: Bluetooth */
static const fx_rgb_t P_ZB      = { 167, 139, 250 };  /* violet: 802.15.4 */
static const fx_rgb_t P_SKY     = { 92, 200, 255 };   /* sky: Wi-Fi clients */
static const fx_rgb_t P_CYAN    = { 46, 230, 214 };   /* the RECON theme's accent */
/* lights only: a deep red for alarms, an ember for flames; a detection's pink (the app's detection
 * pink, P_RID made vivid), the body cam's purple and blue, and the violets of AXEOFF's scan */
static const fx_rgb_t P_RED     = { 255, 0, 24 };
static const fx_rgb_t P_BLUE    = { 0, 70, 255 };
static const fx_rgb_t P_PINK    = { 255, 0, 140 };
static const fx_rgb_t P_PURPLE  = { 170, 0, 255 };
static const fx_rgb_t P_VIOLET  = { 120, 0, 255 };
static const fx_rgb_t P_PLUM    = { 150, 0, 255 };
static const fx_rgb_t P_EMBER   = { 255, 40, 0 };
static const fx_rgb_t P_BLACK   = { 0, 0, 0 };
static const fx_rgb_t P_GOOD    = { 0, 255, 70 };     /* the sound key's green: a key given or taken */

fx_rgb_t fb_vivid(fx_rgb_t c, fx_rgb_t fallback)
{
    int mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
    int mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
    if (mx - mn < FB_GREY) {
        if (!memcmp(&c, &fallback, sizeof c)) {              /* never asks itself again: the RECON cyan, vivid */
            fx_rgb_t cy = { 0, 255, 232 };
            return cy;
        }
        return fb_vivid(fallback, P_CYAN);
    }
    fx_rgb_t o = { (uint8_t)((c.r - mn) * 255 / (mx - mn)), (uint8_t)((c.g - mn) * 255 / (mx - mn)),
                   (uint8_t)((c.b - mn) * 255 / (mx - mn)) };
    return o;
}

static const char *const k_screen[FB_S_COUNT] = {
    "home", "live", "fpv", "dash", "mesh", "settings", "about", "wardrive", "sensors", "sdr", "mcp", "offensive",
    "rotor mic", "siggen", "talk", "presence", "pcap", "detector", "foxhunter", "sky spy", "axeoff", "flock", "blue",
    "dark",
};

const char *fb_screen_name(int screen) { return screen >= 0 && screen < FB_S_COUNT ? k_screen[screen] : "?"; }

int fb_mode_screen(const char *id)
{
    if (!id) return FB_S_BLUE;
    if (!strcmp(id, "detector")) return FB_S_DETECTOR;
    if (!strcmp(id, "foxhunter")) return FB_S_FOXHUNT;
    if (!strcmp(id, "skyspy")) return FB_S_SKYSPY;
    if (!strcmp(id, "axeoff")) return FB_S_AXEOFF;
    if (!strcmp(id, "flock-wifi")) return FB_S_FLOCK;
    if (!strcmp(id, "pcap")) return FB_S_CAPTURE;
    if (!strcmp(id, "mesh")) return FB_S_MESH;             /* MESH NODE: the mesh's own look */
    return FB_S_BLUE;
}

uint16_t fb_hunt_period(int hunt)
{
    if (hunt < 0) return 2200;                               /* no target heard: a slow idle click */
    if (hunt > 255) hunt = 255;
    return (uint16_t)(1400 - hunt * 1300 / 255);             /* far 1.4 s .. on top of it 0.1 s */
}

static fx_side_t side(uint8_t pat, fx_rgb_t a, fx_rgb_t b, uint16_t period, uint8_t phase)
{
    fx_side_t s = { pat, fb_vivid(a, P_CYAN), fb_vivid(b, P_CYAN), period, phase };
    if (pat == FX_P_OFF) s.a = s.b = P_BLACK;
    return s;
}

/* A soft glow of a colour: between FB_GLOW and FB_GLOW_LOW of 255, never as bright as a look's breath
 * and never near dark. */
static fx_side_t glow(fx_rgb_t c, uint16_t period, uint8_t phase)
{
    fx_side_t s = { FX_P_BLEND, fx_dim(c, FB_GLOW), fx_dim(c, FB_GLOW_LOW), period, phase };
    return s;
}

void fb_axeoff_scene(bool near, fx_scene_t *o)
{
    if (near) {
        o->s[FX_FRONT] = side(FX_P_BLEND, P_PINK, P_BLUE, 1600, 0);
        o->s[FX_BACK] = side(FX_P_BLEND, P_BLUE, P_PINK, 1600, 0);
    } else {
        o->s[FX_FRONT] = glow(P_VIOLET, 5000, 0);
        o->s[FX_BACK] = glow(P_PLUM, 5000, 128);
    }
}

/* The theme's accent, and its second colour if it is one an LED can show and not the accent again. */
static void theme_pair(const fb_theme_t *th, fx_rgb_t *acc, fx_rgb_t *par)
{
    *acc = fb_vivid(th ? th->accent : P_CYAN, P_CYAN);
    *par = fb_vivid(th ? th->title : P_BLE, P_BLE);
    if (!memcmp(par, acc, sizeof *par)) *par = fb_vivid(P_BLE, P_CYAN);
}

void fb_scene(int screen, const fb_theme_t *th, int hunt, fx_scene_t *o)
{
    fx_rgb_t acc, par;
    theme_pair(th, &acc, &par);
    fx_side_t f, b;
    switch (screen) {
    case FB_S_LIVE:      f = side(FX_P_PULSE, acc, acc, 2000, 0);       b = side(FX_P_BREATHE, par, par, 3000, 64); break;
    case FB_S_FPV:       f = side(FX_P_STATUS, P_BLE, P_BLE, 2000, 0);  b = side(FX_P_BREATHE, P_FPV, P_FPV, 2500, 0); break;
    case FB_S_DASH:      f = side(FX_P_BREATHE, acc, acc, 3500, 0);     b = side(FX_P_PULSE, par, par, 2500, 128); break;
    case FB_S_MESH:      f = side(FX_P_HEART, acc, acc, 1600, 0);       b = side(FX_P_BLEND, acc, P_WIFI, 5000, 0); break;
    case FB_S_SETTINGS:  f = side(FX_P_BREATHE, acc, acc, 6000, 0);     b = side(FX_P_BREATHE, par, par, 6000, 128); break;
    case FB_S_ABOUT:     f = side(FX_P_BLEND, acc, par, 6000, 0);       b = side(FX_P_BLEND, par, acc, 6000, 0); break;
    case FB_S_WARDRIVE: {                               /* scanning with a fix (fb_wardrive_scene) */
        fx_scene_t w;
        fb_wardrive_scene(th, FB_WD_ON, &w);
        f = w.s[FX_FRONT];
        b = w.s[FX_BACK];
        break;
    }
    case FB_S_SENSORS:   f = side(FX_P_BREATHE, P_AXON, P_AXON, 3000, 0); b = side(FX_P_BLEND, P_AXON, P_WIFI, 5000, 0); break;
    case FB_S_SDR:       f = side(FX_P_STATUS, acc, acc, 2000, 0);      b = side(FX_P_SPARKLE, acc, par, 900, 0); break;
    case FB_S_MCP:       f = side(FX_P_BREATHE, P_SKY, P_SKY, 2500, 0); b = side(FX_P_SPARKLE, P_SKY, P_ZB, 1500, 0); break;
    case FB_S_OFFENSIVE: f = side(FX_P_HEART, P_RED, P_RED, 1100, 0);   b = side(FX_P_FLAME, P_FPV, P_EMBER, 900, 0); break;
    case FB_S_ROTOR:     f = side(FX_P_PULSE, P_RID, P_RID, 900, 0);    b = side(FX_P_BREATHE, P_ZB, P_ZB, 2600, 0); break;
    case FB_S_SIGGEN:    f = side(FX_P_STROBE, P_RED, P_RED, 1000, 0);  b = side(FX_P_BREATHE, P_ALPR, P_ALPR, 2000, 128); break;
    case FB_S_TALK:      f = side(FX_P_BREATHE, P_WIFI, P_WIFI, 3000, 0); b = side(FX_P_BLEND, P_WIFI, P_CYAN, 4000, 0); break;
    case FB_S_PRESENCE:  f = side(FX_P_HEART, P_ZB, P_ZB, 1000, 0);     b = side(FX_P_BLEND, P_ZB, P_BLE, 4000, 0); break;
    case FB_S_CAPTURE:   f = side(FX_P_SPARKLE, P_ZB, P_WIFI, 900, 0);  b = side(FX_P_BLEND, P_BLE, P_ZB, 3000, 0); break;
    case FB_S_DETECTOR:  f = side(FX_P_PULSE, P_DET, P_DET, 2400, 0);   b = side(FX_P_SPARKLE, P_DET, P_CYAN, 2000, 0); break;
    case FB_S_FOXHUNT: {
        uint16_t p = fb_hunt_period(hunt);
        f = side(FX_P_GEIGER, P_FPV, P_FPV, p, 0);
        b = side(FX_P_BREATHE, P_AXON, P_AXON, (uint16_t)(hunt < 0 ? 3000 : 600 + p), 0);
        break;
    }
    case FB_S_SKYSPY:    f = side(FX_P_PULSE, P_RID, P_RID, 1600, 0);   b = side(FX_P_BLEND, P_RID, P_ZB, 5000, 0); break;
    case FB_S_AXEOFF: {                                 /* scanning, nothing caught (fb_axeoff_scene) */
        fx_scene_t w;
        fb_axeoff_scene(false, &w);
        f = w.s[FX_FRONT];
        b = w.s[FX_BACK];
        break;
    }
    case FB_S_FLOCK:     f = side(FX_P_HEART, P_ALPR, P_ALPR, 1800, 0); b = side(FX_P_BREATHE, P_AXON, P_AXON, 3600, 128); break;
    case FB_S_BLUE:      f = side(FX_P_BREATHE, P_BLE, P_BLE, 3000, 0); b = side(FX_P_PULSE, P_BLE, P_BLE, 2000, 128); break;
    case FB_S_DARK:      f = side(FX_P_OFF, P_BLACK, P_BLACK, 1000, 0); b = f; break;
    case FB_S_HOME:
    default:             f = side(FX_P_BREATHE, acc, acc, 4000, 0);     b = side(FX_P_BLEND, acc, par, 7000, 128); break;
    }
    o->s[FX_FRONT] = f;
    o->s[FX_BACK] = b;
}

/* ------------------------------------------------------------ FOXHUNTER's spin sweep */
/* A vivid colour of a hue, 0 .. 359 degrees: one channel full, one off, the third between. */
static fx_rgb_t hue_rgb(int h)
{
    h %= 360;
    if (h < 0) h += 360;
    uint8_t f = (uint8_t)((h % 60) * 255 / 60);
    fx_rgb_t o;
    switch (h / 60) {
    case 0: o.r = 255; o.g = f; o.b = 0; break;                     /* red to yellow */
    case 1: o.r = (uint8_t)(255 - f); o.g = 255; o.b = 0; break;    /* yellow to green */
    case 2: o.r = 0; o.g = 255; o.b = f; break;                     /* green to cyan */
    case 3: o.r = 0; o.g = (uint8_t)(255 - f); o.b = 255; break;    /* cyan to blue */
    case 4: o.r = f; o.g = 0; o.b = 255; break;                     /* blue to magenta */
    default: o.r = 255; o.g = 0; o.b = (uint8_t)(255 - f); break;   /* magenta to red */
    }
    return o;
}

static int level_ok(int level) { return level < 0 ? 0 : level > 255 ? 255 : level; }

fx_rgb_t fb_heat(int level)
{
    /* sky blue (200) at the floor down the hues to a hot orange-red (15) at the peak: never through
     * the blues, purples, magentas and pinks of the detections (the body cam's blue is 224) */
    return hue_rgb(200 - (185 * level_ok(level) + 127) / 255);
}

uint8_t fb_heat_bright(int level)
{
    int l = level_ok(level);
    return (uint8_t)(FB_HEAT_DIM + ((255 - FB_HEAT_DIM) * l * l + 32512) / 65025);   /* squared: an even rise to an eye */
}

void fb_hunt_scene(int level, bool spot, fx_scene_t *o)
{
    if (spot) {                                         /* the flashes (fb_hunt_pulse) over an ember */
        fx_rgb_t ember = fx_dim(fb_heat(255), FB_HUNT_EMBER);
        fx_side_t f = { FX_P_SOLID, ember, ember, 1000, 0 }, b = { FX_P_OFF, P_BLACK, P_BLACK, 1000, 0 };
        o->s[FX_FRONT] = f;
        o->s[FX_BACK] = b;
        return;
    }
    fx_rgb_t c = fx_dim(fb_heat(level), fb_heat_bright(level));
    fx_side_t f = { FX_P_SOLID, c, c, 1000, 0 }, b = { FX_P_BREATHE, c, c, FB_HUNT_BREATH_MS, 0 };
    o->s[FX_FRONT] = f;
    o->s[FX_BACK] = b;
}

void fb_hunt_pulse(uint16_t period_ms, fx_event_t *o)
{
    fx_event_t e = { FX_E_BLINK, FX_EF_BOTH, FB_HUNT_PRIO, 1, fb_heat(255), P_BLACK,
                     fx_period_ok((uint16_t)(period_ms + FB_HUNT_SLACK_MS)) };
    *o = e;
}

void fb_hunt_settle(fx_event_t *o)
{
    /* nothing over the look for the shortest event there is: it takes a flash's place and ends */
    fx_event_t e = { FX_E_GLINT, FX_EF_BOTH, FB_HUNT_PRIO, 1, P_BLACK, P_BLACK, FX_PERIOD_MIN };
    *o = e;
}

/* ------------------------------------------------------------ WARDRIVE */
void fb_wardrive_scene(const fb_theme_t *th, int wd, fx_scene_t *o)
{
    fx_rgb_t acc, par;
    theme_pair(th, &acc, &par);
    switch (wd) {
    case FB_WD_OFF:                                     /* the switch off: resting */
        o->s[FX_FRONT] = side(FX_P_BREATHE, acc, acc, 8000, 0);
        o->s[FX_BACK] = side(FX_P_OFF, P_BLACK, P_BLACK, 1000, 0);
        break;
    case FB_WD_NOFIX:                                   /* scanning, nowhere to place a find: amber pings */
        o->s[FX_FRONT] = side(FX_P_BREATHE, acc, acc, 5000, 0);
        o->s[FX_BACK] = side(FX_P_PULSE, P_AXON, P_AXON, 1300, 0);
        break;
    case FB_WD_ON:
    default:                                            /* scanning with a fix */
        o->s[FX_FRONT] = side(FX_P_BREATHE, acc, acc, 5000, 0);
        o->s[FX_BACK] = side(FX_P_PULSE, par, par, 2600, 0);
        break;
    }
}

void fb_wardrive_find(const fb_theme_t *th, fx_event_t *o)
{
    fx_rgb_t acc, par;
    theme_pair(th, &acc, &par);
    fx_event_t e = { FX_E_GLINT, FX_EF_FRONT, FB_FIND_PRIO, 1, par, P_BLACK, 300 };
    *o = e;
}

/* A colour's hue, 0 .. 359 degrees; 0 for a grey. */
static int hue(fx_rgb_t c)
{
    int mx = c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b);
    int mn = c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b);
    int d = mx - mn, h;
    if (!d) return 0;
    if (mx == c.r) h = 60 * (c.g - c.b) / d;
    else if (mx == c.g) h = 120 + 60 * (c.b - c.r) / d;
    else h = 240 + 60 * (c.r - c.g) / d;
    return (h + 360) % 360;
}

int fb_hue_gap(fx_rgb_t a, fx_rgb_t b)
{
    int d = hue(a) - hue(b);
    if (d < 0) d = -d;
    return d > 180 ? 360 - d : d;
}

void fb_boot_scene(const fb_theme_t *th, fx_scene_t *o)
{
    fx_rgb_t acc = fb_vivid(th ? th->accent : P_CYAN, P_CYAN);
    fx_rgb_t t = th ? th->title : P_BLACK;
    int mx = t.r > t.g ? (t.r > t.b ? t.r : t.b) : (t.g > t.b ? t.g : t.b);
    int mn = t.r < t.g ? (t.r < t.b ? t.r : t.b) : (t.g < t.b ? t.g : t.b);
    fx_rgb_t back = acc;
    bool own = th && mx - mn >= FB_GREY;                 /* the theme's second colour is a colour */
    if (own) back = fb_vivid(t, P_BLE);
    if (!own || fb_hue_gap(acc, back) < FB_BOOT_GAP) {   /* white names, or too like the accent */
        fx_rgb_t pink = fb_vivid(P_RID, P_CYAN), cyan = fb_vivid(P_CYAN, P_BLE);
        back = fb_hue_gap(acc, pink) >= fb_hue_gap(acc, cyan) ? pink : cyan;
    }
    o->s[FX_FRONT] = side(FX_P_BREATHE, acc, acc, FB_BOOT_BREATH_MS, 0);
    o->s[FX_BACK] = side(FX_P_BREATHE, back, back, FB_BOOT_BREATH_MS, 0);
}

/* ------------------------------------------------------------ touches */
static const char *const k_ui[FB_UI_COUNT] = { "tap", "press", "swipe left", "swipe right", "open", "close" };
const char *fb_ui_name(int ev) { return ev >= 0 && ev < FB_UI_COUNT ? k_ui[ev] : "?"; }

int fb_ui_rank(int ev)
{
    static const int8_t k_rank[FB_UI_COUNT] = { 1, 2, 3, 3, 5, 4 };
    return ev >= 0 && ev < FB_UI_COUNT ? k_rank[ev] : 0;
}

void fb_pending_add(fb_pending_t *p, int ev)
{
    if (ev < 0 || ev >= FB_UI_COUNT) return;
    if (p->ev < 0 || fb_ui_rank(ev) >= fb_ui_rank(p->ev)) p->ev = (int8_t)ev;
}

int fb_motor_steps(const uint16_t *ms, int n, uint8_t duty, uint16_t out_ms[FB_STEPS_MAX], uint8_t out_duty[FB_STEPS_MAX])
{
    int k = 0;
    if (!ms || n <= 0 || !duty) return 0;
    if (n > FB_BUZZ_MAX) n = FB_BUZZ_MAX;
    for (int i = 0; i < n; ++i) {
        if (i % 2) {                                        /* off */
            out_ms[k] = ms[i];
            out_duty[k++] = 0;
        } else if (duty >= FB_KICK_DUTY || ms[i] <= FB_KICK_MS) {
            out_ms[k] = ms[i];
            out_duty[k++] = duty > FB_KICK_DUTY ? duty : FB_KICK_DUTY;
        } else {                                            /* the kick, then the level */
            out_ms[k] = FB_KICK_MS;
            out_duty[k++] = FB_KICK_DUTY;
            out_ms[k] = (uint16_t)(ms[i] - FB_KICK_MS);
            out_duty[k++] = duty;
        }
    }
    return k;
}

static bool dark(fx_rgb_t c) { return c.r < 8 && c.g < 8 && c.b < 8; }

void fb_ui(int ev, const fx_scene_t *look, fx_rgb_t accent, fx_event_t *l, fb_buzz_t *z)
{
    fx_rgb_t fc = look ? look->s[FX_FRONT].a : accent, bc = look ? look->s[FX_BACK].a : accent;
    if (dark(fc) || (look && look->s[FX_FRONT].pat == FX_P_OFF)) fc = accent;
    if (dark(bc) || (look && look->s[FX_BACK].pat == FX_P_OFF)) bc = fc;
    fc = fb_vivid(fc, P_CYAN);
    bc = fb_vivid(bc, P_CYAN);
    memset(l, 0, sizeof *l);
    memset(z, 0, sizeof *z);
    l->count = 1;
    switch (ev) {
    case FB_UI_TAP:
        *l = (fx_event_t){ FX_E_GLINT, FX_EF_FRONT, 10, 1, fx_dim(fc, 150), P_BLACK, 140 };
        z->ms[0] = 22;
        z->n = 1;
        break;
    case FB_UI_PRESS:
        *l = (fx_event_t){ FX_E_GLINT, FX_EF_BOTH, 12, 1, fx_dim(bc, 150), P_BLACK, 160 };
        z->ms[0] = 30;
        z->n = 1;
        break;
    case FB_UI_SWIPE_L:
    case FB_UI_SWIPE_R:
        *l = (fx_event_t){ FX_E_SWEEP, (uint8_t)(FX_EF_BOTH | (ev == FB_UI_SWIPE_R ? FX_EF_REVERSE : 0)), 14, 1,
                           fx_dim(fc, 210), P_BLACK, 280 };
        z->ms[0] = 12;
        z->n = 1;
        break;
    case FB_UI_OPEN:
        *l = (fx_event_t){ FX_E_SWELL, FX_EF_BOTH, 30, 1, fc, bc, 450 };
        z->ms[0] = 34;
        z->ms[1] = 50;
        z->ms[2] = 26;
        z->n = 3;
        break;
    case FB_UI_CLOSE:
        *l = (fx_event_t){ FX_E_DIP, FX_EF_BOTH, 20, 1, P_BLACK, P_BLACK, 320 };
        z->ms[0] = 32;
        z->n = 1;
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------ detections */
static const char *const k_det[FB_D_COUNT] = { "drone", "police", "alpr", "tracker", "meshtastic", "detection" };
const char *fb_det_name(int kind) { return kind >= 0 && kind < FB_D_COUNT ? k_det[kind] : "?"; }

int fb_det_severity(int kind)
{
    static const int8_t k_sev[FB_D_COUNT] = { 4, 5, 4, 3, 1, 2 };
    return kind >= 0 && kind < FB_D_COUNT ? k_sev[kind] : 0;
}

void fb_det(int kind, fx_event_t *l, fb_buzz_t *z)
{
    memset(l, 0, sizeof *l);
    memset(z, 0, sizeof *z);
    /* Every kind flashes pink, the police body cam purple and blue; each its own rhythm and buzz, the
     * buzz a notice's (FB_ALERT_DUTY): whole pulses of 100 ms or more, never ticks. */
    switch (kind) {
    case FB_D_DRONE: {          /* pink swapping front and back; three even pulses */
        *l = (fx_event_t){ FX_E_ALT, FX_EF_BOTH, 200, 4, P_PINK, P_BLACK, 200 };
        static const uint16_t k[] = { 120, 90, 120, 90, 120 };
        memcpy(z->ms, k, sizeof k);
        z->n = 5;
        break;
    }
    case FB_D_POLICE: {         /* a body cam: purple and blue swapping, fast; a long buzz and two short */
        *l = (fx_event_t){ FX_E_ALT, FX_EF_BOTH, 220, 6, P_PURPLE, P_BLUE, 180 };
        static const uint16_t k[] = { 300, 110, 110, 90, 110 };
        memcpy(z->ms, k, sizeof k);
        z->n = 5;
        break;
    }
    case FB_D_ALPR: {           /* three slow pink flashes, both sides; two long buzzes */
        *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 210, 3, P_PINK, P_BLACK, 260 };
        static const uint16_t k[] = { 250, 130, 250 };
        memcpy(z->ms, k, sizeof k);
        z->n = 3;
        break;
    }
    case FB_D_TRACKER: {        /* a quick pink flutter; four quick pulses */
        *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 190, 4, P_PINK, P_BLACK, 160 };
        static const uint16_t k[] = { 100, 80, 100, 80, 100, 80, 100 };
        memcpy(z->ms, k, sizeof k);
        z->n = 7;
        break;
    }
    case FB_D_MESHT: {          /* one long pink flash; one pulse */
        *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 100, 1, P_PINK, P_BLACK, 500 };
        z->ms[0] = 150;
        z->n = 1;
        break;
    }
    case FB_D_OTHER:
    default: {                  /* a detector's match: two pink flashes; two pulses */
        *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 180, 2, P_PINK, P_BLACK, 240 };
        static const uint16_t k[] = { 120, 100, 120 };
        memcpy(z->ms, k, sizeof k);
        z->n = 3;
        break;
    }
    }
}

void fb_det_on(int screen, int kind, fx_event_t *l, fb_buzz_t *z)
{
    fb_det(kind, l, z);
    if (screen == FB_S_AXEOFF && kind == FB_D_POLICE) l->a = P_PINK;
}

int fb_det_kind(uint8_t dk)
{
    if (dk & DK_FOX) return -1;
    if (dk & (DK_AXON | DK_BODYCAM)) return FB_D_POLICE;
    if (dk & DK_FLOCK) return FB_D_ALPR;
    if (dk & DK_TRACKER) return FB_D_TRACKER;
    if (dk & DK_MESHT) return FB_D_MESHT;
    return FB_D_OTHER;
}

bool fb_det_gate(uint32_t now, uint32_t *last_ms, int *last_sev, int kind)
{
    int sev = fb_det_severity(kind);
    if (*last_ms) {
        uint32_t since = now - *last_ms;
        bool gap = since >= FB_DET_GAP_MS;
        bool breaks = sev > *last_sev && since >= FB_DET_BREAK_MS;
        if (!gap && !breaks) return false;
    }
    *last_ms = now ? now : 1u;
    *last_sev = sev;
    return true;
}

/* ------------------------------------------------------------ SDR's FPV find */
void fb_fpv_find(fx_event_t *l, fb_buzz_t *z)
{
    /* two quick pulses, the back light red with each (a flash's period is a pulse and its gap), at a
     * drone's rank: an FPV transmitter is one's video */
    static const uint16_t k[] = { 100, 120, 100 };
    memset(z, 0, sizeof *z);
    memcpy(z->ms, k, sizeof k);
    z->n = 3;
    *l = (fx_event_t){ FX_E_BLINK, FX_EF_BACK, 200, 2, P_RED, P_BLACK, (uint16_t)(k[0] + k[1]) };
}

/* ------------------------------------------------------------ the sound key's end */
void fb_key_end(int ok, fx_event_t *l, fb_buzz_t *z)
{
    memset(z, 0, sizeof *z);
    if (ok) {
        /* a key given or taken: both lights green, four flashes, one with each note of the rising
         * tune (shell_chime_key: a note every 160 ms, the last held), the motor on with each note and
         * off between: three pulses and a long one with the last. Over every touch, under the
         * detections that matter. */
        static const uint16_t k[] = { 100, 60, 100, 60, 100, 60, 260 };
        memcpy(z->ms, k, sizeof k);
        z->n = 7;
        *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 150, 4, P_GOOD, P_BLACK, (uint16_t)(k[0] + k[1]) };
    } else {
        /* it failed: both lights red, two slow flashes, one long buzz under the low tone */
        z->ms[0] = 300;
        z->n = 1;
        *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 150, 2, P_RED, P_BLACK, 300 };
    }
}

/* ------------------------------------------------------------ FREEDRIVER's find */
void fb_net_find(fx_event_t *l, fb_buzz_t *z)
{
    /* three flashes of green on both sides, one with each rising note of its tune (shell_chime_net: a
     * note every 160 ms, the last held) and each pulse of the motor: good news, at the sound key's rank */
    static const uint16_t k[] = { 100, 60, 100, 60, 220 };
    memset(z, 0, sizeof *z);
    memcpy(z->ms, k, sizeof k);
    z->n = 5;
    *l = (fx_event_t){ FX_E_BLINK, FX_EF_BOTH, 150, 3, P_GOOD, P_BLACK, (uint16_t)(k[0] + k[1]) };
}

int fb_test_find(const char *name)
{
    if (!name) return -1;
    for (int i = 0; i < FB_UI_COUNT; ++i)
        if (!strcmp(name, k_ui[i])) return i;
    if (!strcmp(name, "swipe")) return FB_UI_SWIPE_L;
    for (int i = 0; i < FB_D_COUNT; ++i)
        if (!strcmp(name, k_det[i])) return FB_UI_COUNT + i;
    if (!strcmp(name, "axon")) return FB_UI_COUNT + FB_D_POLICE;
    if (!strcmp(name, "flock")) return FB_UI_COUNT + FB_D_ALPR;
    if (!strcmp(name, "det") || !strcmp(name, "match")) return FB_UI_COUNT + FB_D_OTHER;
    if (!strcmp(name, "fpv")) return FB_T_FPV;
    if (!strcmp(name, "key")) return FB_T_KEY;
    if (!strcmp(name, "keyfail")) return FB_T_KEYFAIL;
    if (!strcmp(name, "net")) return FB_T_NET;
    return -1;
}
