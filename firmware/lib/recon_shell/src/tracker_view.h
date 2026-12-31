#pragma once
/**
 * tracker_view.h - the motion tracker on the Recon's screen, for any radar: the kit on the Grove port
 * (SENSORS, app_sensors.cpp) or a mesh radar (PRESENCE's tracker view, a hold on its cone). Drawn by
 * tracker_core.h to the user's picture, thirty frames a second, only what changes: a wave out from the tracker on each
 * knock, each person a blob lit as it reaches them, the metres to the nearest in the notch, heart rate and
 * breathing in the bar. Its sound on the buzzer, as the user's reference has it: a knock every 0.7 s whoever
 * is there; while someone is, the contact tone every 1.4 s, higher the closer the nearest (shell.cpp keeps
 * the beat on a timer of its own).
 *
 * Its sound has a switch of its own, kept (the top button on the tracker, or SETTINGS > DISPLAY > TRACKER
 * SOUND: the user's "options to mute sound on phone or recon itself"), on top of the Buzzer switch; off, a
 * small SOUND OFF shows in its corner. Not a hold: a hold on the screen is the shell's "up a menu".
 */
#include <stdbool.h>
#include <stdint.h>

#define TRACKER_VIEW_TG 3

/* A reading older than this is never drawn or pinged, whatever the caller says (ms): each caller keeps to
 * its own, shorter (a mesh radar's SENSE_PEOPLE_MS), this is the last word. */
#define TRACKER_STALE_MS 4000u

/* What the radar says now. */
typedef struct {
    bool there;                        /* someone there, its readings fresh (the caller's limit) */
    bool silent;                       /* the radar gone quiet: said someone was there, nothing since; or not heard.
                                        * Nobody shown, nothing pinged, and the screen says RADAR SILENT */
    float dist, hr, br;                /* metres, per minute, per minute; NAN: not known */
    int ntg;                           /* people it placed */
    float tg[TRACKER_VIEW_TG][2];      /* each: metres across its face (+ to its right), metres out */
    float range;                       /* how far it sees, metres */
    uint32_t at;                       /* millis() of the reading (the gyro's help starts again at each): its age */
} tracker_in_t;

bool tracker_view_open(void);          /* its art made and kept (PSRAM); false: no memory, nothing shown */
void tracker_view_close(void);
bool tracker_view_due(uint32_t now);   /* the next frame is due */

/* One frame of in, drawn and pushed, its sound played. gyro: the radar turns with the Recon (the kit
 * mounted on it), so the Recon's gyro swings the people between its reports; a mesh radar stands still.
 * Call it when tracker_view_due (thirty frames a second), with the newest reading: a new one (another at)
 * is taken up, and the people shown glide to it. */
void tracker_view_frame(const tracker_in_t *in, bool gyro, uint32_t now);

/* How it has drawn since the last call (the `tracker` console line), counted afresh from here. */
typedef struct {
    uint32_t ms;                       /* over this long */
    uint32_t frames, whole;            /* frames drawn; of them whole */
    uint32_t draw_us, draw_us_max;     /* a frame's time, drawn and sent: mean, longest */
    uint32_t px;                       /* pixels sent a frame */
    uint32_t reads;                    /* new readings taken up */
    uint32_t age_ms, age_ms_max;       /* from a reading's arrival to its first frame: mean, longest */
    uint32_t gap_ms, gap_ms_max;       /* between new readings: mean, longest */
} tracker_view_stats_t;
void tracker_view_stats(tracker_view_stats_t *st);

bool tracker_view_sound(void);         /* its own sound switch (kept; on until switched off) */
void tracker_view_sound_toggle(void);  /* off or on again, with a toast */
