/*
 * det_sound_core.h - the detection sounds' timing, as AXE-OFF does them (colonelpanichacks/axeoff):
 * a rising arpeggio when something is caught (feedback.cpp's play_det), a "lub-dub" heartbeat while
 * it is still heard, faster the stronger it is, and a falling two-note when nothing has been heard
 * for DSND_LOST_MS. No Arduino: the host tests (test/host/det_sound_test.cpp) run it.
 *
 * Each second feedback.cpp counts what is present (a detection heard within DSND_LOST_MS, first heard
 * after the display started, not muted, not the fox's own target): how many, the strongest of their
 * last signals, and whether one is a threat (a police body cam, an ALPR camera, a drone). A threat
 * beats for as long as it is there; anything else (a tracker, a Meshtastic node) for its first
 * DSND_CALM_MS, so a neighbour's node does not beat all day. The heartbeat waits DSND_FIRST_MS after
 * the first catch, so the arrival's arpeggio plays out first.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DSND_LOST_MS       15000u   /* nothing heard this long: lost */
#define DSND_CALM_MS       60000u   /* a non-threat beats this long after it came */
#define DSND_FIRST_MS      700u     /* the first beat after the arrival's arpeggio */
#define DSND_RSSI_FAR      (-90)
#define DSND_RSSI_NEAR     (-40)
#define DSND_PERIOD_FAR_MS  2000u   /* weak: a beat every 2 s */
#define DSND_PERIOD_NEAR_MS 250u    /* strong: every quarter second */

enum { DSND_NONE, DSND_BEAT, DSND_LOST };

typedef struct {
    bool present;              /* something is heard */
    uint32_t since;            /* when it began */
    uint32_t calmSince;        /* when the newest non-threat came (its minute of beats) */
    uint32_t next;             /* the next beat */
    int lastCount;             /* the count at the last tick (a new one restarts the calm minute) */
} dsnd_t;

/* The beat's period for a signal of rssi dBm: 2 s at -90 and weaker, 250 ms at -40 and stronger. */
static inline uint32_t dsnd_period(int rssi)
{
    if (rssi <= DSND_RSSI_FAR) return DSND_PERIOD_FAR_MS;
    if (rssi >= DSND_RSSI_NEAR) return DSND_PERIOD_NEAR_MS;
    return DSND_PERIOD_FAR_MS - (uint32_t)(rssi - DSND_RSSI_FAR) * (DSND_PERIOD_FAR_MS - DSND_PERIOD_NEAR_MS) /
                                    (uint32_t)(DSND_RSSI_NEAR - DSND_RSSI_FAR);
}

/* A tick: n present, the strongest's rssi, whether a threat is among them. DSND_BEAT: play the
 * heartbeat; DSND_LOST: play the lost sound. */
static inline int dsnd_tick(dsnd_t *s, uint32_t now, int n, int rssi, bool threat)
{
    if (n <= 0) {
        s->lastCount = 0;
        if (!s->present) return DSND_NONE;
        s->present = false;
        return DSND_LOST;
    }
    if (!s->present) {
        s->present = true;
        s->since = s->calmSince = now;
        s->next = now + DSND_FIRST_MS;
        s->lastCount = n;
        return DSND_NONE;
    }
    if (n > s->lastCount) s->calmSince = now;    /* another came: its minute */
    s->lastCount = n;
    if (!threat && now - s->calmSince >= DSND_CALM_MS) return DSND_NONE;
    if ((int32_t)(now - s->next) < 0) return DSND_NONE;
    s->next = now + dsnd_period(rssi);
    return DSND_BEAT;
}

/* When the next tick is due: the beat's own time, so a 250 ms beat keeps time (the caller ticks at
 * least this often, its own check every second at most). */
static inline uint32_t dsnd_due_in(const dsnd_t *s, uint32_t now)
{
    if (!s->present) return 1000u;
    int32_t d = (int32_t)(s->next - now);
    return d <= 0 ? 0u : (uint32_t)d;
}
