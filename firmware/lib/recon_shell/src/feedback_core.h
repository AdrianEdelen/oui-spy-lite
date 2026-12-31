#pragma once
/**
 * feedback_core.h - what the Recon's lights and its vibration motor do: a look for every screen,
 * a short light and tick for every touch, and a light and buzz for each kind of detection. The
 * tables and the small rules around them; plain C, no hardware, tested on the host
 * (test/host/feedback_test.cpp). feedback.cpp sends the looks and lights to the C5 (fx_core.h,
 * link_proto.h LINK_T_FX) and plays the buzzes (haptic.cpp).
 *
 * Looks: each screen (a module, a Unified Blue mode, the menus) its own, front and back each
 * their own pattern so they play together, never a mirror. The menus and the screens drawn in the
 * theme's two colours take the theme's (SETTINGS > DISPLAY > THEME); the modes take the colour the
 * app gives what they find (shell.h: Remote ID hot pink, FPV orange, Flock red, detector lime, Wi-Fi
 * green, Bluetooth blue, 802.15.4 violet ...; AXEOFF a soft violet). Every colour is made vivid
 * first (its weakest channel taken out, its strongest at full: fb_vivid), so no LED ever shows a
 * washed-out white; a near-grey colour (the RECON theme's white names) gives way to a partner.
 * At home with a Unified Blue mode running, the lights wear that mode's look.
 *
 * Touches (fb_ui): short and subtle. A tap glints the front in the look's colour, a button press
 * both sides, a page swipe sweeps across (front to back, or back to front), a mode opening swells
 * in its new colour, closing dips the lights. Ticks of 12-34 ms: felt, not heard. A push (a tap, a
 * button, opening or closing) is the firmest, 22-34 ms; a page swipe the lightest, 12 ms. The
 * events of one pass collapse into the one that ranks highest (the tap that opened a mode: the
 * opening).
 *
 * Detections (fb_det): a drone, a police body cam (Axon's, I-PRO's, Motorola Solutions' gear), an
 * ALPR camera (Flock), an item tracker, a Meshtastic node, another detector match: every one
 * flashes pink on both sides (the app's detection pink), the police body cam purple and blue (pink and
 * blue on AXEOFF's screen); each kind its own rhythm and its own buzz.
 * The beep is the catcher's own (the Detector's beeps, the C5's hit beep, a drone's). At most one
 * every FB_DET_GAP_MS, unless a more severe kind comes after FB_DET_BREAK_MS (a police cam just
 * after a Meshtastic node is not held back).
 *
 * SDR's FPV scan finding a transmitter on a channel (fb_fpv_find): the back light flashes red twice,
 * each flash with a fast pulse of the motor; the front keeps the receiver's signal light.
 *
 * FREEDRIVER finding a network whose internet works (fb_net_find): both lights flash green three times,
 * one with each rising note of its tune and each pulse of the motor.
 */
#include <stdbool.h>
#include <stdint.h>

#include "fx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The screens with a look of their own. */
enum {
    FB_S_HOME,        /* the main menu and the pages of tiles, no mode running */
    FB_S_LIVE,
    FB_S_FPV,
    FB_S_DASH,
    FB_S_MESH,
    FB_S_SETTINGS,
    FB_S_ABOUT,
    FB_S_WARDRIVE,
    FB_S_SENSORS,
    FB_S_SDR,         /* the receiver's own signal light in front (the Recon's ESP-SDR), the theme behind */
    FB_S_MCP,
    FB_S_OFFENSIVE,
    FB_S_ROTOR,
    FB_S_SIGGEN,
    FB_S_TALK,
    FB_S_PRESENCE,
    FB_S_CAPTURE,     /* PCAP, every radio at once */
    FB_S_DETECTOR,    /* Unified Blue's modes */
    FB_S_FOXHUNT,
    FB_S_SKYSPY,
    FB_S_AXEOFF,
    FB_S_FLOCK,
    FB_S_BLUE,        /* any other mode (BLE SNIFF); MESH NODE wears MESH's look */
    FB_S_DARK,        /* the screen off: both lights dark */
    FB_S_COUNT
};

/* The theme's two colours. */
typedef struct { fx_rgb_t accent, title; } fb_theme_t;

/* A colour for an LED: vivid (the weakest channel out, the strongest at 255); a near-grey one
 * (its channels within FB_GREY of each other) is the fallback instead, made vivid too. */
#define FB_GREY 48
fx_rgb_t fb_vivid(fx_rgb_t c, fx_rgb_t fallback);

/* A screen's look. hunt: FOXHUNTER's signal, 0 (far) .. 255 (on top of it), -1 none: the faster
 * its clicks. */
void fb_scene(int screen, const fb_theme_t *th, int hunt, fx_scene_t *out);
const char *fb_screen_name(int screen);
/* FOXHUNTER's click period for a signal (fb_scene), ms. */
uint16_t fb_hunt_period(int hunt);

/* The look while the boot clip plays: both lights breathing together, slowly, each its own colour,
 * the front the theme's accent and the back its second colour. Where that second colour is a grey
 * (white names) or within FB_BOOT_GAP degrees of hue of the accent, the back takes hot pink or the
 * RECON cyan instead, whichever is further from the accent: two colours an eye tells apart, in
 * every theme. */
#define FB_BOOT_BREATH_MS 3000
#define FB_BOOT_GAP       40
void fb_boot_scene(const fb_theme_t *th, fx_scene_t *out);
/* Two colours' hues apart, 0 .. 180 degrees (a grey's hue is 0). */
int fb_hue_gap(fx_rgb_t a, fx_rgb_t b);

/* A Unified Blue mode by its registry id ("detector", "foxhunter", ...). */
int fb_mode_screen(const char *id);

/* ---- FOXHUNTER's spin sweep (fox_feel_core.h; feedback.cpp plays it while the SWEEP view hunts)
 * The signal where the Recon points, level 0 (the sweep's floor) .. 255 (its peak), as a colour from
 * cold to hot: sky blue at the floor, through cyan, green, yellow and orange, to a hot orange-red at
 * the peak (fb_heat: vivid, by hue; never a detection's pink or a body cam's purple or blue), and a brightness rising with it, from FB_HEAT_DIM so the floor still
 * shows (fb_heat_bright). The front shows it steady, the back breathes it. On the strongest spot the
 * front sinks to an ember and the back goes dark, and both flash the hot colour with each pulse of the
 * motor (fb_hunt_pulse: an EVENT as each pulse begins, hold_core.h's rhythm); turned off the spot,
 * fb_hunt_settle ends a flash still playing, so the lights never pulse after the motor stopped. */
#define FB_HUNT_PRIO      40     /* over every touch's light, under every detection's */
#define FB_HUNT_BREATH_MS 1600   /* the back's breath while hunting */
#define FB_HUNT_SLACK_MS  20     /* a flash outlasts its pulse's period this much: a pulse a little late never shows a gap */
#define FB_HEAT_DIM       70     /* of 255: the floor's brightness */
#define FB_HUNT_EMBER     56     /* of 255: the front between the flashes on the spot */
fx_rgb_t fb_heat(int level);
uint8_t fb_heat_bright(int level);
void fb_hunt_scene(int level, bool spot, fx_scene_t *out);
void fb_hunt_pulse(uint16_t period_ms, fx_event_t *out);
void fb_hunt_settle(fx_event_t *out);

/* ---- WARDRIVE (feedback.cpp, on its screen): calm, in the theme's colours. Scanning with a fix: the
 * front breathes the accent slowly, the back pings the theme's second colour. Scanning with no fix (a
 * find can not be placed): the back pings amber, quicker. The switch off: the front breathes slower
 * still and the back is dark. Each new device found this session: a glint of the second colour on the
 * front (fb_wardrive_find), one every FB_FIND_GAP_MS at most, under every detection's light: the pink
 * flash with its buzz and the body cam's purple and blue play over it as they always did. */
enum { FB_WD_OFF, FB_WD_NOFIX, FB_WD_ON };
#define FB_FIND_PRIO   25        /* over a tap's, a press's, a swipe's, a close's light; under a module opening's */
#define FB_FIND_GAP_MS 250
void fb_wardrive_scene(const fb_theme_t *th, int wd, fx_scene_t *out);
void fb_wardrive_find(const fb_theme_t *th, fx_event_t *out);

/* ---- AXEOFF (feedback.cpp, on its screen): scanning, a soft violet glow on both sides, the front's and
 * the back's in turn, at half a look's brightness and never dark: no pink and no blue while there is
 * nothing (the user, 2026-12-12: the red and blue it faded between looked like a catch). Caught: a body
 * cam's flash in pink and blue (fb_det_on), and near, the lights fading between the two, opposite each
 * other, for as long as its heartbeat sounds (det_sound_core.h); then violet again. */
#define FB_GLOW     128          /* of 255: the glow at its brightest ... */
#define FB_GLOW_LOW 56           /* ... and at its softest */
void fb_axeoff_scene(bool near, fx_scene_t *out);

/* ---- touches */
enum { FB_UI_TAP, FB_UI_PRESS, FB_UI_SWIPE_L, FB_UI_SWIPE_R, FB_UI_OPEN, FB_UI_CLOSE, FB_UI_COUNT };

#define FB_BUZZ_MAX 8
typedef struct {
    uint16_t ms[FB_BUZZ_MAX];   /* on, off, on ... (haptic_play) */
    uint8_t n;
} fb_buzz_t;

/* The light and buzz for a touch: the light in the look's own colour (its front's, or its back's
 * for a button), the theme's accent where the look is dark. */
void fb_ui(int ev, const fx_scene_t *look, fx_rgb_t accent, fx_event_t *light, fb_buzz_t *buzz);
const char *fb_ui_name(int ev);
int fb_ui_rank(int ev);               /* which of a pass's touches is kept: higher wins */

/* The touches of one pass, as one: -1 none. */
typedef struct { int8_t ev; } fb_pending_t;
void fb_pending_add(fb_pending_t *p, int ev);

/* ---- the motor */
/* A buzz as the motor plays it (haptic.cpp): each on-step starts with FB_KICK_MS at FB_KICK_DUTY,
 * then the level's duty for the rest of it (an ERM needs about 75 % to start from rest: at LOW or
 * MED alone a 14 ms tick barely turns it); off-steps at 0. A step at FB_KICK_MS or less is all kick;
 * at a duty of FB_KICK_DUTY or more there is none. The times add up to the buzz's own. Duty 0 (OFF):
 * no steps. Returns how many, FB_STEPS_MAX at most. */
#define FB_KICK_DUTY 191   /* of 255, 75 %: 2.5 V, over the 2.3 V the motor may need to start */
#define FB_KICK_MS   8
#define FB_STEPS_MAX (2 * FB_BUZZ_MAX)
int fb_motor_steps(const uint16_t *ms, int n, uint8_t duty, uint16_t out_ms[FB_STEPS_MAX], uint8_t out_duty[FB_STEPS_MAX]);

/* A notice's buzz (a detection, SDR's FPV find, the sound key's end, the boot chime: haptic_alert) is
 * full on, whatever VIBRATE's level, and nothing while it is OFF. The user, 2026-12-09: "vibration per
 * notification needs to be strong!". FB_ALERT_DUTY is 3.2 V of the display's 3.3 V, the top of the
 * LD-SM-430's operating range (2.3-3.2 V; it is rated 2.7 V, VIBRATE's HIGH, which stays the ceiling
 * of what runs on: the sweep's hold, the touches). Each on-step a whole pulse, at least
 * FB_ALERT_MIN_MS (never a tick), at most FB_ALERT_MAX_MS, and a buzz on for FB_ALERT_ON_MAX_MS at most
 * in all, so the strongest pulses stay short. */
#define FB_ALERT_DUTY      247
#define FB_ALERT_MIN_MS    100
#define FB_ALERT_MAX_MS    300
#define FB_ALERT_ON_MAX_MS 600

/* ---- detections */
enum { FB_D_DRONE, FB_D_POLICE, FB_D_ALPR, FB_D_TRACKER, FB_D_MESHT, FB_D_OTHER, FB_D_COUNT };

#define FB_DET_GAP_MS   3000    /* one detection's light and buzz at most this often ... */
#define FB_DET_BREAK_MS 1000    /* ... unless a more severe kind comes this long after */

void fb_det(int kind, fx_event_t *light, fb_buzz_t *buzz);
/* ... on a screen (FB_S_*): the same, but on AXEOFF's, whose scan is a violet, a body cam swaps pink and
 * blue instead of purple and blue. */
void fb_det_on(int screen, int kind, fx_event_t *light, fb_buzz_t *buzz);
const char *fb_det_name(int kind);
int fb_det_severity(int kind);
/* The kind of a dashboard detection from its det_kind.h bits: the police body cam (Axon, or
 * another maker's: DK_BODYCAM) first,
 * then Flock, a tracker, a Meshtastic node, else a detector's match; -1 for the fox's own target
 * (a hunt, not a detection). */
int fb_det_kind(uint8_t dk);
/* Whether a detection of `kind` plays now; if so *last_ms and *last_sev are its. */
bool fb_det_gate(uint32_t now, uint32_t *last_ms, int *last_sev, int kind);

/* ---- SDR's FPV scan: a transmitter newly found on a channel (sdr_link.h sdr_fpv_finds) */
void fb_fpv_find(fx_event_t *light, fb_buzz_t *buzz);

/* ---- The sound key's end (skey_link.cpp): a key given or taken (ok), or a session that failed */
void fb_key_end(int ok, fx_event_t *light, fb_buzz_t *buzz);

/* ---- FREEDRIVER: a network found to reach the internet (freedriver.h freedriver_finds) */
void fb_net_find(fx_event_t *light, fb_buzz_t *buzz);

/* By name, for `led test <name>`: a touch (FB_UI_*), a detection (FB_D_* + FB_UI_COUNT), SDR's FPV
 * find (FB_T_FPV, "fpv"), the sound key's end (FB_T_KEY "key", FB_T_KEYFAIL "keyfail") or FREEDRIVER's
 * find (FB_T_NET, "net"), -1 none. */
#define FB_T_FPV (FB_UI_COUNT + FB_D_COUNT)
#define FB_T_KEY (FB_T_FPV + 1)
#define FB_T_KEYFAIL (FB_T_FPV + 2)
#define FB_T_NET (FB_T_FPV + 3)
#define FB_T_LAST FB_T_NET
int fb_test_find(const char *name);

#ifdef __cplusplus
}
#endif
