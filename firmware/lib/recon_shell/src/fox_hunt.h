#pragma once
/**
 * fox_hunt.h - FOXHUNTER on the Recon's screen (fox_hunt.cpp). One way through
 * a hunt, nothing to learn first:
 *
 *   LIST   nothing hunted: the devices heard lately, six big buttons a page
 *          (name, signal, whole MAC): BLE from the S3's own scan, Wi-Fi 2.4
 *          and 5 GHz and Zigbee (802.15.4) from the C5's survey; strongest
 *          first when it opened; their places hold while it is open (a new
 *          device goes at the end, a signal updates in place), so a button
 *          never moves under a finger. A swipe up or down: the filter (ALL,
 *          WIFI 2.4, BLE, ZIGBEE, WIFI 5G); left or right: the page. Tap one:
 *          it is hunted, and the sweep opens. Last, TYPE A MAC.
 *          A Wi-Fi or Zigbee device hunted: the C5 listens for it alone (on
 *          its Wi-Fi channel), and its frames are the hunt's signal.
 *   SWEEP  the live sweep, running as it opens: turn, and the chart of the
 *          signal against heading fills in as you go; the pink caret and a neon
 *          green line are where you face, a dotted line the best direction.
 *          STOP (ends the hunt), BEST SIGNAL (which way to turn to face it),
 *          WALK (lit while you face it) and MAP.
 *   WALK   that bearing locked: the signal large, CLOSER / FARTHER, the best on
 *          this walk, ON COURSE or which way to turn, the green line (the
 *          bearing) against the caret (you). STOP, SWEEP (again, from here),
 *          BEEP (beeps with the signal; off unless turned on), VIBE (the motor
 *          pulses with the signal; on unless turned off), MAP. With BEEP off,
 *          one chime when the hunt has its target (first heard, or heard
 *          again after 5 s without it; one every 30 s at most).
 *   MAP    the hunt on the map (DASH's map, fox_map.cpp its layer): the fox
 *          track (fox_track.h: each second heard, where, coloured weak to
 *          strong in the theme's two colours), the hot spot, the centroid, the
 *          grid fit's ring, the sweeps' bearings and where they cross, and you;
 *          the signal in the header. Pan, pinch, + / -, FIT, ME as on DASH's
 *          map; BACK (the last block), a swipe right, a pull down, the header
 *          or USR1 go back to SWEEP or WALK. Its block says NO GPS while there
 *          is no fix: nothing goes on the track then.
 * A board with no IMU goes from the list straight to WALK, the signal without
 * a course. The screen follows the target wherever it is set (here, the
 * phone, USB), a probe hunt's too (fox_probe.h: the device asking for a
 * network, `fox target probe`): the same views, the network's name whole in
 * the header ("PROBES FOR <name>" where the row has room), and the last
 * request's age in place of LOST (they come seconds apart). Back: a swipe
 * right or a tap on the header (WALK to a new
 * sweep; the sweep and the list to the firmware's own screen, START / STOP).
 * Buttons: on SWEEP USR1 is WALK and USR2 back; elsewhere USR2 highlights the
 * next button and USR1 presses it.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "shell.h"

bool fox_hunt_has(const char *id);            /* FOXHUNTER: this screen in place of a live list */
/* Another radio's hunt in the same views, SWEEP and WALK (its height too): FPV's receiver on a
 * channel (app_video.cpp), the SDR on a frequency (app_sdr.cpp). Its app opens it, and passes its
 * tick (fox_hunt_service and fox_hunt_tick), touches and buttons through while fox_hunt_active();
 * STOP or back ends the hunt and calls `back` (the app's own screen again). BEEP beeps faster as
 * the signal grows (off unless turned on), VIBE buzzes so (on unless turned off). */
typedef struct {
    const char *app;                         /* the header's first word: "FPV", "SDR" */
    void (*what)(char *out, size_t n);       /* whom it hunts: "R6 5843", "5785 MHZ" */
    bool (*sample)(int *dbm);                /* a new reading since the last call: dBm, or dB on any offset under 0 */
} fox_src_t;
void fox_hunt_open_src(const fox_src_t *src, void (*back)(void));
void fox_hunt_open(void (*back)(void), bool sweep);
bool fox_hunt_active(void);
void fox_hunt_redraw(void);                   /* the view that is open, again (a new theme) */
void fox_hunt_close(void);
void fox_hunt_tick(void);
bool fox_hunt_touch(touch_event_t ev, int x, int y);
bool fox_hunt_button(int btn);
/* Back one level (the bottom button twice, App.back): a card on the map to the map, the map to the
 * view it came from, WALK to a new sweep, the sweep and the list to whoever opened it (its back).
 * False while it is not open. */
bool fox_hunt_back(void);
/* The firmware screen's SWEEP tile: the bearing, or what the sweep is doing. */
void fox_hunt_sweep_text(char *o, size_t n, uint16_t *col);
/* From the shell loop while FOXHUNTER runs, whichever screen is up: the target's signal every
 * 250 ms (PSRAM, freed when the hunt stops) and the VIBE pulses. */
void fox_hunt_service(void);
/* Foxhunter runs with its BEEP on: beeps that have no end (a voice over TALK has the buzzer first: piezo_voice.cpp). */
bool fox_hunt_beeps(void);
/* From c5_coscan.cpp: the C5's survey lines (DEV: Wi-Fi and 802.15.4 devices, for the list), its
 * frames while one of them is hunted (the hunt's signal), and what the C5 should listen to then:
 * true while the target is one of the C5's (its band, and its Wi-Fi channel to stay on, 0 none). */
void fox_hunt_c5_dev(const char *json, int len);
void fox_hunt_c5_frame(uint8_t phy, uint8_t ch, int8_t rssi, const uint8_t *d, uint16_t len);
bool fox_hunt_c5_focus(uint8_t *bands, uint8_t *lock);
bool fox_hunt_on(void);                       /* Foxhunter hunts: a device of any radio, or who asks for a network */
