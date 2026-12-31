/*
 * radar_array_core.h - radar arrays: several mesh radars (Seeed's MR60BHA2 kit on the sensor-node
 * firmware) in one printed mount, each facing its own way, seen as one round view (PRESENCE,
 * app_presence.cpp; the app's Sensors > MESH has the same, app/lib/data/radar_array.dart).
 *
 * An array is a name and its radars, each with its facing in the mount: degrees clockwise from the
 * array's front (0), as the print holds it (four sides: 0, 90, 180, 270; three: 0, 120, 240). The app
 * keeps the arrays with the fleet's settings and sends them here (`rarray set`), where they are kept
 * in NVS (app_presence.cpp) for the Recon's own view.
 *
 * A radar's people come in its own frame (sense_store.h tg: metres across its face, + to its right,
 * and out from it). In the array's frame (x to the right of its front, y ahead of it) a person a
 * radar facing f places at (x, y) is at
 *     X = x cos f + y sin f,   Y = y cos f - x sin f
 * (the radar's bearing to them, plus f; the same range). The radars stand at the array's middle: a
 * mount's few centimetres between them are less than a radar places anyone to.
 *
 * The cones overlap at their edges, so one person there is placed by two radars at once. Placings from
 * two radars at the same time (within RA_MERGE_MS of each other) and place (within RA_MERGE_M) are one
 * person, one dot where they average; two placings from the same radar are never merged (it says they
 * are two people). Pairs are taken nearest first, a dot never holding two placings of one radar.
 *
 * Only the people a radar's frames carry are placed: since 5bdcad50 those are only people its own gate
 * agreed on (sensor-node mr60_core.h: a walking path, a heart and breathing rate in range, or back where
 * one was last agreed), and only while its frames still say them (sense_store_people). Never its word
 * "someone" with nobody placed, never a distance alone.
 *
 * Plain C for the host tests (test/host/radar_array_test.cpp).
 */
#ifndef RADAR_ARRAY_CORE_H
#define RADAR_ARRAY_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RA_ARRAYS   4        /* arrays kept */
#define RA_RADARS   8        /* radars an array holds (the Recon keeps 8 sensors: sense_store.h) */
#define RA_NAME     24       /* a name's bytes with its end: 23 characters */
#define RA_MERGE_M  0.7f     /* two radars' placings this near are one person */
#define RA_MERGE_MS 1000u    /* and this near in time (a moving person's TRACK frames come 0.1 s apart, a still one's 0.5 s) */
#define RA_PTS      (RA_RADARS * 3)   /* placings an array has at once: sense_store.h SENSE_STORE_TG each */

typedef struct {
    uint8_t id[3];           /* its node */
    int16_t facing;          /* degrees clockwise from the array's front, 0..359 */
} ra_radar_t;

typedef struct {
    char name[RA_NAME];      /* printable ASCII, no quote or backslash */
    uint8_t n;
    ra_radar_t r[RA_RADARS];
} ra_array_t;

/* A person a radar placed at (x, y) in its own frame, as the array sees them, the radar facing deg. */
void ra_rotate(float deg, float x, float y, float *ax, float *ay);

/* One placing in the array's frame: which of its radars (0..RA_RADARS-1) and when (ms). */
typedef struct {
    float x, y;
    uint8_t radar;
    uint32_t at;
} ra_pt_t;

/* One person: where (the mean of their placings), which radars placed them (a bit each), how many. */
typedef struct {
    float x, y;
    uint16_t radars;
    uint8_t n;
} ra_dot_t;

/* The people n placings are (above): up to cap of them into out, in the order their first placing came. */
int ra_merge(const ra_pt_t *pts, int n, float gate_m, uint32_t gate_ms, ra_dot_t *out, int cap);

/* ---------------------------------------------------------------- the arrays kept */
int ra_count(void);
const ra_array_t *ra_at(int i);                /* NULL past the end */
uint32_t ra_gen(void);                         /* bumps with every change */
/* Into slot (0..ra_count(): ra_count() adds one): 1 changed, 0 the same already, -1 no room or not fit. */
int ra_set(int slot, const ra_array_t *a);
int ra_del(int slot);                          /* 1 gone, 0 no such */
void ra_clear(void);

/* An array from its line: "ID:deg,ID:deg,... NAME" (the console's `rarray set <slot> ...`; the name the
 * rest of the line, its spaces kept). 1 read, 0 not: a bad id or facing, none, too many, the same radar
 * twice, no name, a name too long or with a quote, backslash or a byte outside printable ASCII. */
int ra_parse(const char *line, ra_array_t *out);

/* An array as its line (ra_parse reads it back); its length. */
size_t ra_line(const ra_array_t *a, char *out, size_t cap);

/* Every array as one block for NVS; its length (0: it will not go in cap). ra_unpack: 1 read (the
 * arrays replaced), 0 not ours (nothing changed). */
size_t ra_pack(uint8_t *buf, size_t cap);
int ra_unpack(const uint8_t *buf, size_t len);
#define RA_PACK_MAX (2 + RA_ARRAYS * (1 + RA_NAME + 1 + RA_RADARS * 5))

#ifdef __cplusplus
}
#endif

#endif
