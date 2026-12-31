/**
 * feedback.cpp - the lights' looks, and a light and a buzz for each touch and new detection
 * (feedback.h). What each looks like is feedback_core.c's; the C5 animates it (fx_core.h), the
 * motor plays it (haptic.cpp). Everything here runs in the shell loop's task (the console's verbs
 * too: rbmesh_tick), so nothing needs a lock.
 */
#include "feedback.h"

#include <Arduino.h>
#include <string.h>

#include "apps.h"
#include "c5_coscan.h"
#include "c5_ota.h"
#include "det_kind.h"         /* DK_*: which kinds are threats (they beat for as long as they are there) */
#include "det_sound_core.h"   /* the detection sounds' timing: AXE-OFF's arrive, heartbeat, lost */
#include "feedback_core.h"
#include "freedriver.h"
#include "fx_core.h"
#include "fx_now.h"   /* FX_SCENE_NOW: the crosshair's colour shown at once */
#include "haptic.h"
#include "hold_core.h"
#include "launcher.h"
#include "link_proto.h"
#include "map_points.h"
#include "neo_led.h"
#include "rb_dash.h"
#include "rb_led.h"     /* the LED switch: every light off, FLASHLIGHT's too */
#include "rb_wardrive.h"
#include "sdr_link.h"
#include "shell.h"
#include "torch_core.h"
#include "ui_kit.h"

extern int fox_signal(uint32_t *ago_ms) __attribute__((weak));   /* blue_modes: FOXHUNTER's target */
extern bool fox_tracking(void) __attribute__((weak));

#define LOOK_MS    100      /* the screen looked at this often */
#define RESEND_MS  5000     /* the look again this often (a C5 restarted, a packet lost; the C5 keeps
                               it 30 s, then goes to its own) */
#define HUNT_MS    1000     /* FOXHUNTER's clicks change pace at most this often */
#define CHECK_MS   250      /* new detections looked for this often */
#define NEW_MS     5000     /* a detection this fresh plays (older ones were there before) */
#define HUNT_FAR   (-95)    /* dBm: FOXHUNTER's slowest clicks ... */
#define HUNT_NEAR  (-35)    /* ... and its fastest */
#define SCREEN_DARK (-1)    /* the screen off: the lights dark too */
#define BOOT_RESEND_MS 400  /* the boot look again this often while the clip plays (the C5 may still be starting) */
#define FPV_GAP_MS 400      /* SDR's FPV finds: a flash and pulses at most this often (one more waits for its end) */
#define NET_GAP_MS 1500     /* FREEDRIVER's finds: the same */
#define NET_SAY_MS 5000     /* ... and the found one's name, this long */
#define FEEL_MS    500      /* the spin sweep's word lasts this long (fox_hunt.cpp says it every pass) */
#define COLOUR_MS  500      /* a screen's colour lasts this long after it was last said (feedback_colour) */

static fb_pending_t s_pend = { -1 };
static fx_scene_t s_look;          /* the look now (sent or not) */
static int s_screen = FB_S_HOME;   /* whose, SCREEN_DARK while the screen is off */
static int s_hunt = -1;            /* FOXHUNTER's signal in it, 0 .. 255, -1 none */
static uint32_t s_huntMs;
static bool s_sent;                /* the C5 has s_sentLook (as far as we know) */
static fx_scene_t s_sentLook;
static uint32_t s_sentMs;
static int s_sentImg = -1;         /* the C5 image it went to */
static uint32_t s_sentN;           /* looks sent */
static uint32_t s_lookMs;
static int s_feel = -1;            /* FOXHUNTER's spin sweep: the signal where the Recon points, 0 .. 255; -1 not hunting */
static bool s_feelSpot;            /* ... it points at the strongest spot: the lights flash with the motor's pulses */
static uint32_t s_feelMs;          /* when fox_hunt.cpp last said */
static uint32_t s_feelPulses;      /* the hold's pulses as last seen (haptic_hold_pulses) */
static bool s_feelFlash;           /* a flash of the spot may still be playing on the C5 */
static bool s_camNear;             /* a police body cam is around (det_sound: while it beats) */
static bool s_colOn;               /* a screen's own colour said (feedback_colour) ... */
static fx_rgb_t s_col;             /* ... this one ... */
static uint32_t s_colMs;           /* ... last at this */
static bool s_colNow;              /* ... said with every picture (feedback_colour_now): taken and shown at once */
static bool s_colShown;            /* the look is a colour of the screen's: s_colLook, taken at s_colLookMs */
static fx_rgb_t s_colLook;
static uint32_t s_colLookMs;
static fx_rgb_t s_torch;           /* FLASHLIGHT's colour on the back, full scale; black: out */
static torch_tx_t s_torchTx;       /* what the C5 was told of it */

/* ------------------------------------------------------------ the look */
static fx_rgb_t fx_of(rgb_t c)
{
    fx_rgb_t o = { c.r, c.g, c.b };
    return o;
}

/* The screen in front, as feedback_core.h knows them. At home: the theme's look, whatever mode
 * runs behind it, so cycling themes on the main menu shows each one's colours (the user, 2026-12-08);
 * a mode's catches still flash over it. */
static int screen_open(void)
{
    int m;
    switch (shell_active_app()) {
    case -1: return FB_S_HOME;
    case APP_IDX_live: return FB_S_LIVE;
    case APP_IDX_video: return FB_S_FPV;
    case APP_IDX_blue:                              /* the firmware whose screen is up */
        m = blue_mode_on_screen();
        if (m < 0) m = blue_mode_running();
        return m >= 0 ? fb_mode_screen(blue_mode_id(m)) : FB_S_BLUE;
    case APP_IDX_capture: return FB_S_CAPTURE;
    case APP_IDX_dash: return FB_S_DASH;
    case APP_IDX_mesh: return FB_S_MESH;
    case APP_IDX_settings: return FB_S_SETTINGS;
    case APP_IDX_about: return FB_S_ABOUT;
    case APP_IDX_wardrive: return FB_S_WARDRIVE;
    case APP_IDX_sensors: return FB_S_SENSORS;
    case APP_IDX_sdr: return FB_S_SDR;
    case APP_IDX_ai: return FB_S_MCP;
    case APP_IDX_offensive: return FB_S_OFFENSIVE;
    case APP_IDX_mic: return FB_S_ROTOR;
    case APP_IDX_siggen: return FB_S_SIGGEN;
    case APP_IDX_talk: return FB_S_TALK;
    case APP_IDX_presence: return FB_S_PRESENCE;
    case APP_IDX_flashlight: return FB_S_DARK;      /* both looks dark: the back is the flashlight's (feedback_torch) */
    default: return FB_S_HOME;
    }
}
static int screen_now(void) { return shell_screen_on() ? screen_open() : SCREEN_DARK; }

/* FOXHUNTER's target heard lately: its signal, 0 (far) .. 255 (on top of it) in 16 steps; -1 not. */
static int hunt_now(void)
{
    if (!fox_signal || !fox_tracking || !fox_tracking()) return -1;
    int rssi = fox_signal(nullptr);
    if (!rssi) return -1;
    int v = (rssi - HUNT_FAR) * 255 / (HUNT_NEAR - HUNT_FAR);
    v = v < 0 ? 0 : v > 255 ? 255 : v;
    return (v >> 4) * 17;
}

static fx_rgb_t accent_now(void) { return fx_of(ui_theme_accent_rgb()); }
static fb_theme_t theme_now(void) { return fb_theme_t{ accent_now(), fx_of(ui_theme_title_rgb()) }; }

/* The spin sweep's look, on the screen of its hunt: FOXHUNTER's, or FPV's (C5VRX plays looks too);
 * never ESP-SDR's (FB_S_SDR is that image's own) or a dark screen. */
static bool feel_now(int screen, uint32_t now)
{
    return s_feel >= 0 && now - s_feelMs < FEEL_MS && (screen == FB_S_FOXHUNT || screen == FB_S_FPV);
}

/* WARDRIVE's state, for its look: the switch, and a fix to place what it finds. */
static int wd_state(void)
{
    if (!wdOn()) return FB_WD_OFF;
    double lat, lon;
    float acc;
    return wdGpsFix(lat, lon, acc) ? FB_WD_ON : FB_WD_NOFIX;
}

/* A screen's own colour, while it is said and its screen is in front: both sides steady in the colour last
 * taken, a new one taken no sooner than FB_COLOUR_STEP_MS after it (the C5's fade into it over by then). */
static bool colour_now(int screen, uint32_t now, fx_scene_t *out)
{
    if (!s_colOn || now - s_colMs >= COLOUR_MS || screen != FB_S_SENSORS) {
        s_colShown = false;
        return false;
    }
    if (!s_colShown || (!fx_rgb_eq(s_col, s_colLook) && (s_colNow || now - s_colLookMs >= FB_COLOUR_STEP_MS))) {
        s_colLook = s_col;
        s_colLookMs = now;
    }
    s_colShown = true;
    for (int i = 0; i < FX_SIDES; ++i) {
        fx_side_t &d = out->s[i];
        d.pat = FX_P_SOLID;
        d.a = d.b = s_colLook;
        d.period = 1000;
        d.phase = 0;
    }
    return true;
}

#if defined(RB_DOOM) && RB_DOOM
/* DOOM's lights while it has the screen (feedback_game). */
#define GAME_PRIO 20                                /* over a touch's light, under a find's, a hunt's, a detection's */
static fx_scene_t s_game;
static uint32_t s_gameMs;
static bool s_gameOn;
static bool s_gameLook, s_gameSent;                 /* the look now, the last one sent, are its own: shown at once, as the room flickers */

static_assert(DOOM_L_GLINT == FX_E_GLINT && DOOM_L_BLINK == FX_E_BLINK && DOOM_L_SWEEP == FX_E_SWEEP && DOOM_L_SWELL == FX_E_SWELL &&
              DOOM_L_ALT == FX_E_ALT, "doom_feel.h: the flashes by fx_core.h's numbers");
static_assert(DOOM_G_OFF == FX_P_OFF && DOOM_G_SOLID == FX_P_SOLID && DOOM_G_BREATHE == FX_P_BREATHE && DOOM_G_PULSE == FX_P_PULSE &&
              DOOM_G_HEART == FX_P_HEART && DOOM_G_BLEND == FX_P_BLEND && DOOM_G_FLAME == FX_P_FLAME, "doom_feel.h: the looks by fx_core.h's numbers");

/* A game has the screen: DOOM, or another that app_doom.cpp plays. */
static bool game_open(void)
{
    const int a = shell_active_app();
#if defined(RB_WOLF) && RB_WOLF
    if (a == APP_IDX_wolf) return true;
#endif
#if defined(RB_QUAKE) && RB_QUAKE
    if (a == APP_IDX_quake) return true;
#endif
    return a == APP_IDX_doom;
}

static bool game_now(int screen, uint32_t now, fx_scene_t *out)
{
    s_gameLook = s_gameOn && now - s_gameMs < COLOUR_MS && screen != SCREEN_DARK && game_open();
    if (s_gameLook) *out = s_game;
    return s_gameLook;
}
#endif

/* The look for the screen now (s_look, s_screen). */
static void look_now(uint32_t now)
{
    int screen = screen_now();
    int hunt = screen == FB_S_FOXHUNT ? hunt_now() : -1;
    if (hunt != s_hunt && (hunt < 0 || s_hunt < 0 || now - s_huntMs >= HUNT_MS)) {
        s_hunt = hunt;
        s_huntMs = now;
    }
    s_screen = screen;
    if (colour_now(screen, now, &s_look)) return;   /* the screen's own colour (SENSORS' thermal camera) */
#if defined(RB_DOOM) && RB_DOOM
    if (game_now(screen, now, &s_look)) return;
#endif
    fb_theme_t th = theme_now();
    if (feel_now(screen, now))
        fb_hunt_scene((s_feel >> 4) * 17, s_feelSpot, &s_look);   /* 16 steps: a new look only when it moves one */
    else if (screen == FB_S_WARDRIVE)
        fb_wardrive_scene(&th, wd_state(), &s_look);
    else if (screen == FB_S_AXEOFF)
        fb_axeoff_scene(s_camNear, &s_look);
    else
        fb_scene(screen == SCREEN_DARK ? FB_S_DARK : screen, &th, s_hunt, &s_look);
}

/* The C5 image with lights: COSCAN_IMG_SCAN or _VRX while the link is the board's to talk on,
 * COSCAN_IMG_SDR while the Recon's own ESP-SDR has it (FX in its CAPS: the looks go as its FX lines,
 * sdr_link.cpp); else -1 (an ESP-SDR without lights, an update or an image switch under way, not
 * heard yet). */
static int lights_img(void)
{
    int img = coscan_c5_image();
    if (img == COSCAN_IMG_SDR) return sdr_lights() ? img : -1;
    if (img != COSCAN_IMG_SCAN && img != COSCAN_IMG_VRX) return -1;
    if (shell_link_diverted() || c5OtaBusy()) return -1;
    return img;
}

/* The look to the C5 when it changed, the image did, or now and then; the level just before it. */
static void look_send(uint32_t now, bool force)
{
    int img = lights_img();
    if (img < 0) {
        s_sent = false;                             /* whoever has the C5 next hears it afresh */
        return;
    }
    if (!force && s_sent && img == s_sentImg && fx_scene_eq(&s_look, &s_sentLook) && now - s_sentMs < RESEND_MS) return;
    uint8_t p[FX_SCENE_LEN + 1];
    int n = fx_scene_pack(&s_look, p);
    if (s_colShown && s_colNow && img != COSCAN_IMG_SDR) p[n++] = FX_SCENE_NOW;   /* the C5 shows it at once */
#if defined(RB_DOOM) && RB_DOOM
    else if (s_gameLook && s_gameSent && img != COSCAN_IMG_SDR) p[n++] = FX_SCENE_NOW;
    s_gameSent = s_gameLook;
#endif
    if (img == COSCAN_IMG_SDR) {
        if (!sdr_fx_level((uint8_t)neo_led_level()) || !sdr_fx_scene(p, (size_t)n)) {
            s_sent = false;                         /* the session moved on: again at the next look */
            return;
        }
    } else {
        shell_link_command(LINK_CMD_LED, (uint8_t)neo_led_level());
        shell_link_send(LINK_T_FX, LINK_FX_SCENE, 0, p, n);
    }
    s_sentLook = s_look;
    s_sentImg = img;
    s_sentMs = now;
    s_sent = true;
    s_sentN++;
}

/* ------------------------------------------------------------ lights and buzzes */
static void light(const fx_event_t *ev)
{
    if (ev->shape == FX_E_NONE || neo_led_level() == NEO_OFF) return;
    uint32_t now = millis();
    look_now(now);
    look_send(now, false);                          /* the C5 has the look it plays over */
    if (!s_sent) return;
    uint8_t p[FX_EVENT_LEN];
    int n = fx_event_pack(ev, p);
    if (s_sentImg == COSCAN_IMG_SDR) sdr_fx_event(p, (size_t)n);
    else shell_link_send(LINK_T_FX, LINK_FX_EVENT, 0, p, n);
}

#if defined(RB_DOOM) && RB_DOOM
static fx_rgb_t fx_of(doom_rgb_t c) { return fx_rgb_t{ c.r, c.g, c.b }; }
/* The front light, by the screen: a tenth less bright to the eye, and a tenth of that again (the user, 2026-12-12
 * and 13), two thirds of its light. */
static fx_rgb_t fx_front(doom_rgb_t c) { return fx_dim(fx_of(c), 168); }

void feedback_game(const doom_glow_t g[2])
{
    const uint32_t now = millis();
    const bool was = s_gameOn && now - s_gameMs < COLOUR_MS;
    fx_scene_t n;
    n.s[FX_FRONT] = fx_side_t{ g[0].pat, fx_front(g[0].a), fx_front(g[0].b), g[0].ms, g[0].phase };
    n.s[FX_BACK] = fx_side_t{ g[1].pat, fx_of(g[1].a), fx_of(g[1].b), g[1].ms, g[1].phase };
    s_gameMs = now;
    s_gameOn = true;
    if (was && fx_scene_eq(&n, &s_game)) return;
    s_game = n;
    look_now(now);
    look_send(now, false);
}

bool feedback_game_shows(void) { return s_gameLook && s_sent && fx_scene_eq(&s_sentLook, &s_game); }

void feedback_game_flash(const doom_flash_t *f)
{
    const fx_event_t e = { f->shape, (uint8_t)(f->both ? FX_EF_BOTH : FX_EF_FRONT), GAME_PRIO, f->count, fx_front(f->a), fx_front(f->b), f->ms };
    light(&e);
}
#endif

/* A touch: its light, and its tick unless a detection's buzz (or the boot's hum) is playing;
 * `test` plays the light and the tick whatever plays. On FLASHLIGHT's screen no light, only the tick:
 * the one light there is the one asked for (its red keeps eyes used to the dark). */
static void play_ui(int ev, bool test)
{
    uint32_t now = millis();
    look_now(now);                                  /* a module just opened: its look first */
    look_send(now, false);
    fx_event_t l;
    fb_buzz_t z;
    fb_ui(ev, &s_look, accent_now(), &l, &z);
    if (test || shell_active_app() != APP_IDX_flashlight) light(&l);
    if (z.n && (test || !haptic_busy())) haptic_play(z.ms, z.n);
}

static bool det_threat(int kind) { return kind == FB_D_POLICE || kind == FB_D_ALPR || kind == FB_D_DRONE; }

static void play_det(int kind)
{
    fx_event_t l;
    fb_buzz_t z;
    fb_det_on(screen_open(), kind, &l, &z);
    (void)z;                                        /* the motor goes with the sound's notes (shell.cpp alert_play) */
    shell_sound_arrive(det_threat(kind));           /* AXE-OFF's: a rising arpeggio, a threat's higher */
    light(&l);
}

/* The spin sweep on the strongest spot: a flash with each pulse the hold begins (the motor turning or
 * not: VIBE off, the lights still pulse to its rhythm), seen within a pass of the shell loop; turned
 * off the spot, or the hunt over, a flash still playing is ended, so the lights stop with the motor. */
static void feel_flash(uint32_t now)
{
    uint32_t p = haptic_hold_pulses();
    bool spot = s_feelSpot && feel_now(screen_now(), now);
    if (spot && p != s_feelPulses) {
        fx_event_t e;
        fb_hunt_pulse(HOLD_PULSE_MS, &e);
        light(&e);
        s_feelFlash = true;
    } else if (!spot && s_feelFlash) {
        fx_event_t e;
        fb_hunt_settle(&e);
        light(&e);
        s_feelFlash = false;
    }
    s_feelPulses = p;
}

/* WARDRIVE's finds: each device new to the session (its totals, map_points.h) glints on its screen, one
 * glint every FB_FIND_GAP_MS at most for however many came; none for what was there before. */
static void find_watch(uint32_t now)
{
    static uint32_t s_found, s_glintMs;
    static bool s_primed;
    if (s_glintMs && now - s_glintMs < FB_FIND_GAP_MS) return;
    uint32_t t[MPK_N];
    map_session_totals(t);
    uint32_t n = 0;
    for (int i = 0; i < MPK_N; ++i) n += t[i];
    bool more = s_primed && n > s_found;          /* fewer: NEW SESSION */
    s_found = n;
    s_primed = true;
    if (!more || screen_now() != FB_S_WARDRIVE) return;
    s_glintMs = now ? now : 1;
    fb_theme_t th = theme_now();
    fx_event_t e;
    fb_wardrive_find(&th, &e);
    light(&e);
}

/* SDR's FPV scan found a transmitter on a channel: the back light's two red flashes and two quick pulses. */
static void play_fpv(void)
{
    fx_event_t l;
    fb_buzz_t z;
    fb_fpv_find(&l, &z);
    light(&l);
    if (z.n) haptic_alert(z.ms, z.n);               /* full on; takes over from a tick, and from the sweep's hold */
}

/* The sound key's end (skey_link.cpp, which plays its tune or low tone): a key given or taken, both
 * lights green in step with the tune and the motor's taps; a session that failed, both red and one
 * long buzz. */
void feedback_key(bool ok)
{
    fx_event_t l;
    fb_buzz_t z;
    fb_key_end(ok ? 1 : 0, &l, &z);
    light(&l);
    if (z.n) haptic_alert(z.ms, z.n);               /* full on; takes over from a tick, and from the sweep's hold */
}

/* Once a channel (sdr_fpv_finds counts each transmitter once, however many passes mark it); finds
 * that come together play once, one that comes while it plays waits for its end. */
static void fpv_watch(uint32_t now)
{
    static uint32_t s_seen, s_ms;
    const uint32_t n = sdr_fpv_finds(nullptr);
    if (n == s_seen || (s_ms && now - s_ms < FPV_GAP_MS)) return;
    s_seen = n;
    s_ms = now ? now : 1;
    play_fpv();
}

/* FREEDRIVER: a network's internet works, told once for each network (freedriver_finds), whatever screen is
 * up: so nobody has to watch it while driving. Heard, felt and seen, and its name over the bottom bar, but
 * where FREEDRIVER's own first page says it large. */
static void play_net(void)
{
    fx_event_t l;
    fb_buzz_t z;
    fb_net_find(&l, &z);
    (void)z;                                        /* the motor goes with the tune's notes (shell.cpp alert_play) */
    shell_chime_net();
    light(&l);
}

static void net_watch(uint32_t now)
{
    static uint32_t s_seen, s_ms;
    const freedriver_row_t *r = nullptr;
    const uint32_t n = freedriver_finds(&r);
    if (n == s_seen || (s_ms && now - s_ms < NET_GAP_MS)) return;
    s_seen = n;
    s_ms = now ? now : 1;
    play_net();
    if (!r || freedriver_shows_live()) return;
    char t[56];
    snprintf(t, sizeof t, "INTERNET WORKS: %s", r->ssid[0] ? r->ssid : "NO NAME");
    shell_toast(t, C_ACCENT, NET_SAY_MS);
}

/* What the alert strip calls new (launcher.cpp): the newest detection that is not muted, and a drone
 * first heard just now. A detection plays when the device is new to its detector (a device heard
 * again, an update, does not); never the fox's own target, never what was there at boot. */
static bool s_detPrimed;                           /* what was there at boot has been seen */
static void det_watch(uint32_t now)
{
    static uint32_t s_checkMs, s_detMs, s_droneFirst, s_lastMs;
    static int s_lastSev;
    static char s_detMac[18];
    if (now - s_checkMs < CHECK_MS) return;
    s_checkMs = now;

    const bool s_primed = s_detPrimed;
    int kind = -1;
    const DashDet *d = dash_last_alert();
    if (d && (d->ms != s_detMs || strcmp(d->mac, s_detMac))) {
        s_detMs = d->ms;
        strlcpy(s_detMac, d->mac, sizeof s_detMac);
        if (s_primed && d->isNew && now - d->ms < NEW_MS) kind = fb_det_kind(d->kind);
    }
    DashDrone *drs[DASH_DRONES];
    int nd = dash_drones(drs);
    uint32_t first = s_droneFirst;                  /* the newest drone, by when it was first heard */
    for (int i = 0; i < nd; ++i)
        if ((int32_t)(drs[i]->first - first) > 0) first = drs[i]->first;
    if (first != s_droneFirst) {
        s_droneFirst = first;
        if (s_primed && now - first < NEW_MS && (kind < 0 || fb_det_severity(FB_D_DRONE) > fb_det_severity(kind)))
            kind = FB_D_DRONE;
    }
    s_detPrimed = true;
    if (kind < 0 || !fb_det_gate(now, &s_lastMs, &s_lastSev, kind)) return;
    play_det(kind);
}

/* FLASHLIGHT's colour to the C5 when torch_core.h says: the scanner or C5VRX, the link the board's
 * to talk on; never ESP-SDR (no such command; it never has the C5 while FLASHLIGHT is open), an
 * update or a switch under way: the image after it hears it afresh. Black while the LED switch is off
 * (rb_led.h), at once; lit again as it comes back, if FLASHLIGHT still has it on. */
static void torch_send(uint32_t now)
{
    int img = coscan_c5_image();
    if ((img != COSCAN_IMG_SCAN && img != COSCAN_IMG_VRX) || shell_link_diverted() || c5OtaBusy()) img = -1;
    fx_rgb_t want = s_torch;
    if (!rb_led_on()) want = fx_rgb_t{ 0, 0, 0 };
    if (!torch_tx_due(&s_torchTx, want, img, now)) return;
    uint8_t p[3] = { want.r, want.g, want.b };
    shell_link_send(LINK_T_CMD, LINK_CMD_TORCH, 0, p, 3);
}

void feedback_torch(uint8_t r, uint8_t g, uint8_t b)
{
    s_torch = fx_rgb_t{ r, g, b };
    torch_send(millis());                           /* at once: the light follows the finger */
}

const char *feedback_torch_by(void)
{
    if (!(s_torch.r | s_torch.g | s_torch.b) || !s_torchTx.sent) return NULL;
    return s_torchTx.img == COSCAN_IMG_SCAN ? "the scanner" : s_torchTx.img == COSCAN_IMG_VRX ? "C5VRX" : NULL;
}

/* ------------------------------------------------------------ the shell's calls */
/* The boot clip's look, straight to the C5 whether it has been heard yet or not (it starts with the
 * display, and may not be listening for the first frames: hence again every BOOT_RESEND_MS; the same
 * look again changes nothing there), never to ESP-SDR. The C5 animates the breath itself, so no
 * colour crosses the link per frame. The screen's look goes afresh after it (feedback_tick). */
void feedback_boot(void)
{
    static uint32_t s_bootMs;
    uint32_t now = millis();
    if (s_bootMs && now - s_bootMs < BOOT_RESEND_MS) return;
    if (coscan_c5_image() == COSCAN_IMG_SDR || shell_link_diverted() || c5OtaBusy()) return;
    s_bootMs = now ? now : 1;
    fb_theme_t th = theme_now();
    fx_scene_t sc;
    fb_boot_scene(&th, &sc);
    uint8_t p[FX_SCENE_LEN];
    int n = fx_scene_pack(&sc, p);
    shell_link_command(LINK_CMD_LED, (uint8_t)neo_led_level());
    shell_link_send(LINK_T_FX, LINK_FX_SCENE, 0, p, n);
    s_sent = false;                                 /* the screen's look next, whatever was sent before */
}

/* The heartbeat and the lost sound (det_sound_core.h): threats caught since the display started (not
 * what was there at boot), not muted, not the fox's own target, heard within DSND_LOST_MS; drones too. */
static uint32_t s_dsT0;                            /* threats first heard after this are its */
static void det_sound(uint32_t now)
{
    static dsnd_t s_s;
    static uint32_t s_checkMs;
    if (!s_dsT0) s_dsT0 = now ? now : 1;
    const uint32_t s_t0 = s_dsT0;
    uint32_t due = dsnd_due_in(&s_s, now);
    if (now - s_checkMs < (due < 250u ? due : 250u)) return;
    s_checkMs = now;
    int n = 0, best = -127;
    bool threat = false, cam = false;
    DashDev *devs[DASH_DEVS];
    int nd = dash_devs(devs, false);
    for (int i = 0; i < nd; ++i) {
        const DashDev *d = devs[i];
        if (now - d->last >= DSND_LOST_MS || (int32_t)(d->first - s_t0) <= 0) continue;
        if ((d->kind & DK_FOX) || dash_muted(d->mac)) continue;
        /* only a threat beats and is lost (a police body cam, an ALPR camera; drones below), as AXE-OFF
         * follows Axon alone: a house's trackers and Meshtastic nodes beat nonstop. The rest: the
         * arrival's arpeggio only. */
        if (!(d->kind & (DK_AXON | DK_BODYCAM | DK_FLOCK))) continue;
        ++n;
        if (d->lastRssi > best) best = d->lastRssi;
        threat = true;
        if (d->kind & (DK_AXON | DK_BODYCAM)) cam = true;
    }
    s_camNear = cam;                                /* AXEOFF's lights */
    DashDrone *drs[DASH_DRONES];
    int ndr = dash_drones(drs);
    for (int i = 0; i < ndr; ++i) {
        if (now - drs[i]->last >= DSND_LOST_MS || (int32_t)(drs[i]->first - s_t0) <= 0) continue;
        ++n;
        threat = true;
        if (drs[i]->rssi > best) best = drs[i]->rssi;
    }
    int r = dsnd_tick(&s_s, now, n, best, threat);
    if (r == DSND_BEAT) shell_sound_beat();
    else if (r == DSND_LOST) shell_sound_lost();
}

void feedback_tick(void)
{
    uint32_t now = millis();
    /* Behind the boot clip: the clip's breath, and nothing told. What is found meanwhile (the mode runs
     * already) is told once the first screen is up: what was there before it is settled here, once. */
    if (shell_booting()) {
        feedback_boot();
        if (!s_detPrimed) det_watch(now);
        if (!s_dsT0) s_dsT0 = now ? now : 1;
        return;
    }
    if (now - s_lookMs >= LOOK_MS) {
        s_lookMs = now;
        look_now(now);
        look_send(now, false);
    }
    feel_flash(now);
    find_watch(now);
    det_watch(now);
    det_sound(now);
    fpv_watch(now);
    net_watch(now);
    torch_send(now);                                /* lit: again every second; a new image hears it */
}

void feedback_hunt(int level, bool spot)
{
    bool was = s_feel >= 0;
    s_feel = level < 0 ? -1 : level > 255 ? 255 : level;
    s_feelSpot = s_feel >= 0 && spot;
    s_feelMs = millis();
    if (was && s_feel < 0) s_lookMs = millis() - LOOK_MS;   /* over: the screen's own look the next pass */
}

void feedback_colour(bool on, uint8_t r, uint8_t g, uint8_t b)
{
    bool was = s_colOn;
    s_colOn = on;
    s_colNow = false;
    s_col = fx_rgb_t{ r, g, b };
    s_colMs = millis();
    if (was != on) s_lookMs = s_colMs - LOOK_MS;   /* begun or over: the look the next pass, not up to LOOK_MS on */
}

bool feedback_colour_now(uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t now = millis();
    s_colOn = true;
    s_colNow = true;
    s_col = fx_rgb_t{ r, g, b };
    s_colMs = now;
    uint32_t n = s_sentN;
    look_now(now);
    look_send(now, false);                          /* nothing when the C5 has this look already */
    return s_sentN != n;
}

void feedback_ui(int ev) { fb_pending_add(&s_pend, ev); }

void feedback_pass(void)
{
    int ev = s_pend.ev;
    if (ev < 0) return;
    s_pend.ev = -1;
    play_ui(ev, false);
}

bool feedback_test(const char *name)
{
    if (!strcmp(name, "beat")) return shell_sound_beat(), true;   /* the detection heartbeat's lub-dub */
    if (!strcmp(name, "lost")) return shell_sound_lost(), true;   /* the detection lost sound */
    int t = fb_test_find(name);
    if (t < 0) return false;
    if (t < FB_UI_COUNT) play_ui(t, true);
    else if (t == FB_T_FPV) play_fpv();
    else if (t == FB_T_NET) play_net();
    else if (t == FB_T_KEY || t == FB_T_KEYFAIL) {    /* the sound key's end, with its tune or low tone */
        if (t == FB_T_KEY) shell_chime_key();
        else shell_beep(2000, 250);                 /* as skey_link.cpp's celebrate */
        feedback_key(t == FB_T_KEY);
    } else play_det(t - FB_UI_COUNT);
    return true;
}

void feedback_status(char *o, size_t n)
{
    uint32_t now = millis();
    look_now(now);
    int img = coscan_c5_image();
    const char *who = img == COSCAN_IMG_SCAN ? "the scanner" : img == COSCAN_IMG_VRX ? "C5VRX" : NULL;
    char what[64];
    if (s_colShown) {                                     /* a screen's own colour (SENSORS' thermal camera) */
        snprintf(what, sizeof what, "%s: its colour #%02X%02X%02X", fb_screen_name(s_screen), s_colLook.r, s_colLook.g,
                 s_colLook.b);
    } else if (s_screen >= 0 && feel_now(s_screen, now)) {       /* the spin sweep's meter */
        if (s_feelSpot) snprintf(what, sizeof what, "%s sweep: on the strongest spot", fb_screen_name(s_screen));
        else snprintf(what, sizeof what, "%s sweep: level %d of 255", fb_screen_name(s_screen), s_feel);
    } else if (s_screen == FB_S_WARDRIVE) {
        int wd = wd_state();
        snprintf(what, sizeof what, "wardrive: %s", wd == FB_WD_OFF ? "off" : wd == FB_WD_NOFIX ? "scanning, no fix" : "scanning");
    } else if (s_screen == FB_S_AXEOFF) {
        snprintf(what, sizeof what, "axeoff: %s", s_camNear ? "a body cam near" : "scanning");
    } else if (s_screen >= 0 && shell_active_app() == APP_IDX_flashlight) {
        snprintf(what, sizeof what, "flashlight (both dark)");
    } else {
        snprintf(what, sizeof what, "%s", fb_screen_name(s_screen < 0 ? FB_S_HOME : s_screen));
    }
    if (img == COSCAN_IMG_SDR && sdr_lights()) who = "ESP-SDR";
    if (img == COSCAN_IMG_SDR && !who) snprintf(o, n, "%s", sdr_dark_why());
    else if (!who) snprintf(o, n, "look %s, the C5 not heard yet", what);
    else if (s_screen == SCREEN_DARK) snprintf(o, n, "dark while the screen is off, on %s", who);
    else snprintf(o, n, "look %s on %s", what, who);
    if (s_torch.r | s_torch.g | s_torch.b) {        /* FLASHLIGHT: the back is its */
        size_t k = strlen(o);
        const char *by = feedback_torch_by();
        if (k < n)
            snprintf(o + k, n - k, "; the back the flashlight %u %u %u%s", s_torch.r, s_torch.g, s_torch.b,
                     by ? "" : ", not sent yet");
    }
}
