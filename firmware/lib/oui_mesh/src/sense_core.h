/*
 * sense_core.h - a mesh sensor's readings on the mesh (MESH_T_SENSE), as plain C for the host tests.
 *
 * A sensor node (sensor-node/: the Seeed mmWave radar kit is the first) sends what it reads in
 * frames of their own, about once a second while something is going on and every 15 s when
 * nothing is:
 *
 *   id(3)  ver u8 (1)  seq u16 le  flags u8 (bit0: a change, sent at once)  text
 *
 * The text is the readings as JSON members with no braces round them:
 *
 *   "kind":"radar","pres":1,"hr":71.5,"br":14.2,"dist":0.84,"n":1,"tg":[[0.12,0.80,0.0]]
 *
 * Every board that hears the frame prints it as one line, for its USB and its phone:
 *
 *   SENSE {"node":"ABCDEF","seq":12,"ev":1,"kind":"radar","pres":1,"hr":71.5,...}
 *
 * so a new kind of sensor, or a new reading, needs nothing new on the boards that carry it: only
 * the sensor node and the app know what the keys mean ("kind" names the sensor). A board prints
 * the text only when it is safe on one line and cannot pass for anything but a sensor's own
 * readings: printable ASCII, no backslash, its quotes paired, its brackets balanced outside them,
 * not ending in a comma, none of the keys the line sets itself ("node", "seq", "ev"), at most
 * SENSE_TEXT_MAX characters. Anything else is not printed (and still carried on: a newer board may
 * read it).
 */
#ifndef SENSE_CORE_H
#define SENSE_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SENSE_VER      1
#define SENSE_HDR      7     /* id(3) ver seq(2) flags: the body before the text */
#define SENSE_TEXT_MAX 200   /* fits a sealed 250-byte frame: 223 bytes of packet, 12 of header */
#define SENSE_EV       0x01  /* flags bit0: a change (presence came or went), sent at once */
/* A sensor's detection (someone the radar sees) goes as a MESH_T_DETECT of this type, printed as
 * type SENSE: acked by the home, kept in the catch log, shown and alerted like any detection.
 * Its match names the sensor's kind ("radar"), its desc what it saw ("PRESENCE 0.8m HR72 BR14"), its
 * MAC is the node's own (sense_mac). Older boards print it as type OUI. */
#define SENSE_DTYPE    12
/* The longest SENSE line sense_line writes, with its NUL. */
#define SENSE_LINE_MAX (SENSE_TEXT_MAX + 64)

/* The address a sensor's detections go under: locally administered ("02"), "SN", then the node's
 * id: 02:53:4E:19:B0:38. No radio sends from it, and every sensor node has its own. */
void sense_mac(char out[18], const uint8_t id[3]);

/* 1 when text (n bytes, no NUL needed) may go into a SENSE line as it is (see above). */
int sense_text_ok(const char *text, size_t n);

/* A SENSE body into out: its length, or 0 when the text is not fit for a line or the body would
 * not fit cap. */
size_t sense_pack(uint8_t *out, size_t cap, const uint8_t id[3], uint16_t seq, uint8_t flags,
                  const char *text, size_t n);

/* A sensor's place on the map and the way it faces, kept on the sensor (its NVS) so every app shows
 * the same cone wherever it was placed or aimed from (the user: "a radar's place and aim belong to
 * the fleet"). Set from any app over the mesh as a mode verb line (rblue <id> place ..., the
 * sensor's MESH_CMD_BLUECTL) or on its console; sent in a cfg frame of its own ("cfg":1, below) once
 * a minute, at once when they change and soon after it starts. */
#define SENSE_PLACE_NEVER 0   /* never placed: "at" left out (an app holding a place for it gives it one) */
#define SENSE_PLACE_SET   1   /* "at":[lat,lon], and "aim" when it faces somewhere */
#define SENSE_PLACE_OFF   2   /* taken off the map: "at":[] (the apps take it off too) */

/* A place or aim line, its verb first: "place <lat> <lon> [aim|-]" (aim kept when left out, - none),
 * "place -" (off the map, no aim), "aim <deg>" or "aim -". 1 taken (state, lat, lon and aim set, aim
 * NAN for none, 0 to 360 otherwise), 0 not a place or aim line, -1 one that does not parse (nothing set). */
int sense_place_verb(const char *line, uint8_t *state, double *lat, double *lon, float *aim);

/* The cfg frame's text: its kind, "cfg":1, presence (pres < 0: left out), its place and facing, its
 * cone, then extra (NULL or "": none; else members of the sensor's own, its radio: "txp":20.0,...).
 * Its length, 0 when it would not fit cap or a line. A board prints it as any SENSE text; an app
 * takes the place and facing from it and leaves the readings as they were. */
size_t sense_cfg_text(char *out, size_t cap, const char *kind, int pres, uint8_t state, double lat, double lon,
                      float aim, int fov, float rng, float vr, const char *extra);

/* The line for a body heard over the mesh (or the node's own): its length without the NUL, or -1
 * when the body is short, of another version, or its text is not fit for a line. out gets nothing
 * past cap (SENSE_LINE_MAX always fits). */
int sense_line(char *out, size_t cap, const uint8_t *body, size_t len);

/* A radar's people as fast as it places them (the user: "for the alien style and any motion trackers, it
 * has to be realtime"), in frames of their own beside its SENSE frames: MESH_T_TRACK (17), ttl 1, never
 * relayed, kept out of the duplicate cache (each is the newest; a lost one is mended by the next a tenth
 * of a second later). Small enough to seal in the mesh's smallest frame (64 bytes: 37 of packet, 12 of
 * them its header), so a radar sending ten a second takes about 4 % of the air.
 *
 *   id(3)  ver u8 (1)  seq u16 le  flags u8  n u8  dist u16 le  then per person placed: x i16 le, y i16 le, v i8
 *
 * flags: bit0 someone there, bit1 the distance known, bits 2-3 people placed (0..3). n: people it tracks.
 * dist: centimetres to the nearest. x: centimetres across its face (+ to its right), y: out from it,
 * v: its Doppler steps (SENSE_DOP_MS each, + away). Its seq is its own count, apart from the SENSE
 * frames'. A board prints it as one line, for its USB and its phone:
 *
 *   TRACK {"node":"5E2A01","seq":812,"pres":1,"n":1,"dist":0.84,"tg":[[0.12,0.80,0.17]]}
 *
 * "dist" only when known, "tg" only with someone placed; with nobody: "pres":0,"n":0. */
#define SENSE_TRACK_VER   1
#define SENSE_TRACK_HDR   10                                   /* id(3) ver seq(2) flags n dist(2) */
#define SENSE_TRACK_TG    3
#define SENSE_TRACK_MAX   (SENSE_TRACK_HDR + 5 * SENSE_TRACK_TG)   /* 25 */
#define SENSE_TRACK_PRES  0x01
#define SENSE_TRACK_DIST  0x02
#define SENSE_DOP_MS      0.1728f                              /* the MR60BHA2's Doppler step, m/s */
#define SENSE_TRACK_LINE_MAX 160                               /* the longest TRACK line, with its NUL */

typedef struct {
    uint8_t id[3];
    uint16_t seq;
    int8_t pres;                    /* someone there 1, nobody 0 */
    float dist;                     /* metres to the nearest; NAN not known */
    int n;                          /* people it tracks */
    int ntg;                        /* people placed, 0..SENSE_TRACK_TG */
    float tg[SENSE_TRACK_TG][3];    /* metres across its face, metres out, m/s (+ away) */
} sense_track_t;

/* A TRACK body into out: its length, 0 when it does not fit cap. Numbers past what the body holds are
 * held to its ends (327.67 m across or out, 655.35 m away, 127 Doppler steps). */
size_t sense_track_pack(uint8_t *out, size_t cap, const sense_track_t *t);

/* A TRACK body (padding after it allowed) into t: 1 read, 0 short or another version. */
int sense_track_unpack(const uint8_t *b, size_t len, sense_track_t *t);

/* The TRACK line for a body: its length without the NUL, -1 when the body does not read (out gets ""). */
int sense_track_line(char *out, size_t cap, const uint8_t *b, size_t len);

/* Whether a is newer than b, as sequence numbers that wrap (a later one within half the count). */
static inline int sense_seq_newer(uint16_t a, uint16_t b) { return (int16_t)(uint16_t)(a - b) > 0; }

#ifdef __cplusplus
}
#endif

#endif
