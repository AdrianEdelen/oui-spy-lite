/*
 * sense_store.h - the mesh sensors a board hears, kept for its screen: the Recon's PRESENCE module
 * (recon_shell/src/app_presence.cpp). Each sensor's newest readings from its SENSE frames
 * (sense_core.h), when someone came or went, and when it was last heard. Plain C for the host tests
 * (test/host/sense_test.cpp).
 *
 * A reading the newest frame leaves out is not fresh (the radar sends a rate for 10 s after it read
 * it, a distance for 5 s, people for 3 s), so it is cleared here too: the screen shows what the
 * sensor says now, as the app does. Its kind and its cone (fov, rng, vr) stay as last said. A cfg
 * frame ("cfg":1: its place, facing and cone, sense_core.h sense_cfg_text) leaves the readings be.
 *
 * A radar's people come faster in its TRACK frames (sense_core.h: up to ten a second, the user's
 * motion trackers "have to be realtime"): while they come (one within SENSE_TRACK_HOLD_MS) its people,
 * someone there and the distance are theirs, and its SENSE frames (a second apart, their copies up to
 * 0.7 s late) give only the rest: the rates, the light, the cone.
 *
 * A SENSE frame no newer than the last one taken (its own sequence) is let go: a copy a relay held
 * back, the same frame put in again from LoRa by a bridge (seconds late: it sends one every 5 s at most)
 * or carried by two paths. It says what was, never what is: someone shown again after they went. A
 * radar started again counts from 1: its frames are taken once they are far behind the last
 * (SENSE_SEQ_BACK), or after none for SENSE_SEQ_HOLD_MS.
 *
 * The records live on the heap, PSRAM where there is some, taken when the first sensor is heard:
 * a board that never hears one spends nothing on them.
 */
#ifndef SENSE_STORE_H
#define SENSE_STORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SENSE_STORE_MAX 8        /* sensors kept: the one longest unheard makes room for a new one */
#define SENSE_STORE_TG  3        /* people placed in a cone */
#define SENSE_LIVE_MS   45000u   /* heard this lately: live (three of its 15 s frames missed: not); the app's senseLiveS */
#define SENSE_FRESH_MS  6000u    /* someone there holds this long after its last report at most (a report a second while
                                  * someone is there): the app's senseFreshS, the user's "more realtime, instant" */
#define SENSE_TRACK_HOLD_MS 1500u   /* a TRACK frame this lately: its people hold against its SENSE frames (three of its
                                     * keepalives, 0.5 s apart, missed: not); the app's senseTrackHoldS */
#define SENSE_SEQ_HOLD_MS 60000u   /* a SENSE frame no newer than the last taken is let go this long after it: longer than
                                    * any copy comes late (a relay's a second, the LoRa bridge's its 5 s gap, its far
                                    * side's 1.5 s wait and Meshtastic's hops); the app's senseSeqHoldS */
#define SENSE_SEQ_BACK  64u      /* this many or more behind the last: the radar started again (a frame a second at most
                                  * while someone is there: over a minute late), taken; the app's senseSeqBack */
#define SENSE_STORE_LATE (-1)    /* sense_store_put: let go as no newer than the last taken */
#define SENSE_PEOPLE_MS 2000u    /* a radar's people (who is there, where, how far) are drawn and pinged only this long
                                  * after a frame last said them at most: four of its TRACK keepalives (0.5 s apart), or
                                  * a SENSE frame (a second apart, its copies up to 0.7 s late) and a little. Past it the
                                  * radar is silent: its people are gone from the screens and the trackers, never shown
                                  * old (the user: "i walked away and the alien one kept on beeping"); the app's
                                  * sensePeopleS */

typedef struct {
    uint8_t  id[3];
    struct { char ids[129],lte[71]; float cpu, bat, temp, rh, usb, pluto, wifi, i2c, oak, l, c, r; } cpz;
    char     kind[12];           /* "radar" */
    uint32_t heard_ms;           /* its newest frame */
    uint16_t seq;
    int8_t   pres;               /* someone there 1, nobody 0, not said -1 */
    uint32_t since_ms;           /* when someone came or went (its first frame, until then) */
    uint32_t seen_ms;            /* when someone was last there; 0: not since it was first heard */
    float    hr, br, dist;       /* per minute, per minute, metres; NAN: not in its newest frame */
    int16_t  n;                  /* people it tracks; -1 not said */
    int32_t  lux;                /* the room's light; -1 not said */
    float    fov, rng, vr;       /* its cone: degrees across, presence and vitals range in metres; NAN never said */
    uint8_t  ntg;                /* people it placed */
    float    tg[SENSE_STORE_TG][3];   /* each: metres across its face (+ to its right), out from it, m/s (+ away) */
    uint32_t tg_ms;              /* when its people (someone there, how many, the distance, where) were last said */
    uint32_t said_ms;            /* when a frame last said who is there: its people's frame, or a SENSE frame its TRACK
                                  * frames held back that agrees (still so); 0 never */
    uint32_t sense_ms;           /* its newest SENSE frame taken (seq its sequence); 0 none yet */
    uint32_t track_ms;           /* its newest TRACK frame taken; 0 none yet */
    uint16_t track_seq;          /* that frame's own sequence */
    int8_t   track_pres;         /* and whether it said someone was there */
    /* for the console: frames taken of each kind; TRACK frames let go as not newer (their copies, late
     * ones), SENSE frames as late; the gaps after each TRACK frame that said someone was there, to the
     * next (sense_store_gaps) */
    uint32_t n_sense, n_track, n_old, n_late;
    uint32_t gap_sum, gap_n, gap_max;
} sense_rec_t;

/* A SENSE body (sense_core.h: id, ver, seq, flags, text) heard at now (ms): kept as its sensor's
 * newest. 1 taken, 0 not (short, another version, a text not fit for a line, no memory),
 * SENSE_STORE_LATE let go as no newer than the last taken (above): pass it on no further. */
int sense_store_put(const uint8_t *body, size_t len, uint32_t now);

/* A TRACK body (sense_core.h) heard at now: its sensor's people, when newer than the last it took (its own
 * sequence; with none taken for SENSE_TRACK_HOLD_MS, any: the radar may have restarted). A radar heard
 * first by its TRACK frames is kept as a "radar". 1 taken, 0 not (short, another version, not newer, no
 * memory). */
int sense_store_track(const uint8_t *body, size_t len, uint32_t now);

/* The gaps between sensor i's TRACK frames since the last call: their mean, the longest (ms; 0 with none),
 * how many; counted afresh from here. */
void sense_store_gaps(int i, uint32_t *mean_ms, uint32_t *max_ms, uint32_t *n);

int sense_store_count(void);                     /* sensors kept */
const sense_rec_t *sense_store_at(int i);        /* in the order first heard; NULL past the end */
uint32_t sense_store_gen(void);                  /* bumps with every frame taken */
int sense_store_live(const sense_rec_t *r, uint32_t now);   /* heard within SENSE_LIVE_MS */

/* Its people now: someone there as its frames say, said within SENSE_PEOPLE_MS. Only then are they drawn,
 * their distance shown, the trackers pinged. */
int sense_store_people(const sense_rec_t *r, uint32_t now);

/* Gone silent at now: said someone was there, but no frame has said so within SENSE_PEOPLE_MS; or not heard
 * within SENSE_LIVE_MS. The trackers say the radar is silent then, never show its old people. */
int sense_store_silent(const sense_rec_t *r, uint32_t now);
void sense_store_clear(void);                    /* every sensor forgotten (the tests) */

#ifdef __cplusplus
}
#endif

#endif
