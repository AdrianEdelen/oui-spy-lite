#pragma once
/**
 * thermal_opts.h - a Grove thermal camera's options on the Recon (SENSORS, the camera's screen,
 * OPTIONS), kept in NVS (recon-ui/thOpt, one blob): how the screen draws its picture, what the lights
 * show, the alarms, and two of M5Stack's Thermal2's own settings, which the C5 sets on the unit
 * (sensors.cpp sends them, grove.cpp writes them). The defaults are M5Stack's own demo's
 * (SmoothDraw: 32 subpages a second, noise filter 8, the unit's alarms off) and the Recon's picture
 * as it was (HEAT, smoothed, mirrored as the scene is seen behind the camera).
 *
 * thermal_opts_fix keeps a blob from an older image (or a torn write) to values the screen can use;
 * host-tested (test/host/grove_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The palettes: the Recon's three, then four of M5Stack's (thermal_m5_maps.h; its fifth, grayscale,
 * is WHITE HOT). */
enum { TH_PAL_HEAT, TH_PAL_WHITE, TH_PAL_RAINBOW, TH_PAL_GOLDEN, TH_PAL_SPECTRUM, TH_PAL_IRON, TH_PAL_CAM, TH_PALS };
/* The marks on the picture: the hottest, the coldest and the centre (or a spot tapped) all at once, or
 * one of them with its temperature beside it, as M5Stack's demo marks its highest, lowest or centre. */
enum { TH_MARK_ALL, TH_MARK_HOTTEST, TH_MARK_COLDEST, TH_MARK_CENTER, TH_MARKS };
/* What HOTTEST, COLDEST, their marks, the alarms and the lights look at: the whole picture, or its
 * middle half or quarter each way (M5Stack's monitor area, centred). */
enum { TH_AREA_WHOLE, TH_AREA_HALF, TH_AREA_QUARTER, TH_AREAS };
/* What the NeoPixels show while the camera's screen is up: the theme's look; the colour on the screen where
 * the crosshair points (the centre, or a spot tapped), with every picture drawn; or the hottest pixel's,
 * gliding. CROSS is 1, the "on" kept by an image before it, when "on" was the hottest's colour: a kept
 * "on" is the crosshair's now, the default (an image before this one reads HOTTEST's 2 as its "on"). */
enum { TH_LIGHTS_THEME, TH_LIGHTS_CROSS, TH_LIGHTS_HOTTEST, TH_LIGHTS_N };

#define TH_RATE_MAX   6      /* Thermal2's refresh (0x0B): 0 a subpage every 2 s, doubling to 6, 32 a second. Its 7
                              * (64) wants an 800 kHz bus, which M5 warns a Grove lead does not carry: the C5 runs
                              * 400 kHz and keeps any rate to what its bus carries (32 there, 8 at 100 kHz) */
#define TH_RATE_DEF   6      /* M5's demo */
#define TH_NOISE_MAX  15     /* Thermal2's noise filter (0x0C): 0 off .. 15 */
#define TH_NOISE_DEF  8      /* M5's demo */
#define TH_ALARM_HI_DEF 4000 /* an alarm's level until one is typed: 40 C hot, 10 C cold */
#define TH_ALARM_LO_DEF 1000
#define TH_ALARM_MIN  (-4000)   /* Thermal2 reads -40 .. 300 C or so: a level outside that is refused */
#define TH_ALARM_MAX  30000

typedef struct {
    uint8_t pal;          /* TH_PAL_* */
    uint8_t mark;         /* TH_MARK_* */
    uint8_t blocky;       /* 1: each of the camera's pixels a square block; 0: smoothed between them (bilinear) */
    uint8_t orient;       /* thermal_img.h: THERMAL_MIRROR, THERMAL_FLIP */
    uint8_t area;         /* TH_AREA_* */
    uint8_t rate;         /* 0 .. TH_RATE_MAX */
    uint8_t noise;        /* 0 .. TH_NOISE_MAX */
    uint8_t lights;       /* TH_LIGHTS_* */
    uint8_t hiOn, loOn;   /* the alarms: hotter than hiAt, colder than loAt */
    int16_t hiAt, loAt;   /* hundredths of a degree C */
} thermal_opts_t;

void thermal_opts_defaults(thermal_opts_t *o);
/* Each field into its range (an unknown palette: HEAT, and so on); true when nothing had to change. */
bool thermal_opts_fix(thermal_opts_t *o);

const thermal_opts_t *thermal_opts(void);          /* from NVS the first time it is asked for */
void thermal_opts_set(const thermal_opts_t *o);    /* in use at once (fixed first), kept when it changed */

#ifdef __cplusplus
}
#endif
