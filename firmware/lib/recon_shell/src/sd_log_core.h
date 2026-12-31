#pragma once
/*
 * sd_log_core.h - the card log's own logic, with no Arduino in it (sd_log.h is the
 * Recon's side): the PSRAM queues each file's lines wait in, the writer that moves
 * them to the card a piece at a time, file names, headers and the next part when a
 * file grows big, and the formats (WiGLE CSV, CSV and JSON fields, UTC times, KML)
 * and the drone flights. test/host/sd_log_test.cpp runs it on a computer.
 *
 * The card is reached through SlIo (POSIX calls; the firmware wraps each one in the
 * SPI bus lock). The writer does at most one write or one fsync a call, of at most
 * SL_CHUNK bytes, so a caller in a busy loop decides how often the card is touched.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* ------------------------------------------------------------ the files */
/* A session's files, <dir>/<name>; a file past SL_ROTATE goes on in <base>-2.<ext>. */
enum : uint8_t {
    SLF_WIGLE,      /* wigle.csv       WiGLE CSV 1.6: Wi-Fi and BLE seen with a fix and the clock */
    SLF_WD,         /* wardrive.jsonl  every wardrive line as the console prints it, plus utc and up */
    SLF_DRONES,     /* drones.csv      every Remote ID report: the drones' track points */
    SLF_FLIGHTS,    /* flights.csv     one row per flight, when it ends */
    SLF_KML,        /* flights.kml     each flight's path, start, end and pilot (a whole file always) */
    SLF_DETS,       /* detections.csv  detector hits and alerts, this Recon's and the mesh's */
    SLF_NODES,      /* nodes.csv       where each mesh node, this Recon too, was */
    SLF_FPV,        /* fpv.csv         5.8 GHz video found and lost */
    SLF_PROBES,     /* probes.csv      Wi-Fi probe requests */
    SLF_SENSORS,    /* sensors.jsonl   Grove sensor readings */
    SLF_EVENTS,     /* events.csv      the log's own: session start, clock set, card trouble */
    SLF_N
};
const char *sl_file_base(int f);           /* "wigle" */
const char *sl_file_ext(int f);            /* "csv" */
const char *sl_file_header(int f);         /* the CSV header line, "" for none */
/* <dir>/<base>[-<part>].<ext> */
void sl_file_path(char *out, size_t n, const char *dir, int f, int part);

/* --------------------------------------------------------------- the card */
struct SlIo {
    int (*open)(const char *path, int flags, int mode);
    ssize_t (*write)(int fd, const void *b, size_t n);
    ssize_t (*read)(int fd, void *b, size_t n);
    off_t (*lseek)(int fd, off_t off, int whence);
    int (*fsync)(int fd);
    int (*close)(int fd);
    int (*mkdir)(const char *path, int mode);
};

#define SL_CHUNK     2048           /* the most one write moves */
#define SL_WRITE_MIN 1024           /* a file is written once this much waits ... */
#define SL_HOLD_MS   2000           /* ... or its oldest line is this old */
#define SL_SYNC_MS   5000           /* what was written is made safe (fsync) this often */
#define SL_IDLE_MS   60000          /* a file left alone this long is closed */
#define SL_OPEN_MAX  4              /* files kept open at once (the card's handles are shared) */
#define SL_ROTATE    (32u * 1024u * 1024u)

enum : uint8_t { SL_ST_IDLE, SL_ST_OK, SL_ST_FULL, SL_ST_ERROR };
enum { SL_NOTHING, SL_WROTE, SL_SYNCED, SL_FAILED };

struct SlRing {
    uint8_t *b;
    uint32_t cap, head, tail;       /* bytes in [tail, head) */
};

struct SlFileSt {
    SlRing q;
    int fd;                         /* -1 closed */
    uint16_t part;                  /* 1: wigle.csv, 2: wigle-2.csv ... */
    bool footer;                    /* the file ends with its footer now */
    bool dirty;                     /* written since the last fsync */
    bool midLine;                   /* the last byte written was not a line's end */
    bool hold;                      /* a record still being put in pieces: its footer waits */
    bool fresh;                     /* the next open starts the next part (this one's end is unknown) */
    bool cut;                       /* a record in pieces lost its start: it must be put again */
    uint32_t recWritten;            /* bytes on the card since the footer was last there */
    uint32_t size;                  /* bytes in the file now */
    uint32_t pendMs;                /* when the oldest waiting byte came */
    uint32_t usedMs, syncMs;
    uint32_t lines, dropped;        /* records taken, records lost (queue full) */
    uint64_t written;               /* bytes written this session (every part) */
};

struct SlCore {
    const SlIo *io;
    char dir[64];                   /* the session's directory */
    const char *head[SLF_N];        /* what a new file starts with (sl_session sets the CSV ones) */
    const char *foot[SLF_N];        /* what a file always ends with (KML) */
    SlFileSt f[SLF_N];
    uint8_t state;
    int err;                        /* errno of the failure that stopped it */
    uint32_t rotate;                /* bytes before a file's next part */
    uint32_t rotations;
    int8_t txFile;                  /* a record being put in pieces, -1 none */
    uint32_t txHead, txRoom;
    bool txOver;
};

/* Rings: the caller gives each file its buffer (f[i].q.b, .cap) before sl_init. */
void sl_init(SlCore *c, const SlIo *io);
/* A new session in dir (made when missing): every file starts again at part 1. */
void sl_session(SlCore *c, const char *dir);
/* The same session again (a card back after an error): open files are forgotten. */
void sl_resume(SlCore *c);

/* One whole record (a line, a KML folder): false when its queue has no room (counted). */
bool sl_put(SlCore *c, int f, const char *s, size_t n, uint32_t now);
/* A record in pieces: begin with the most it can be, add, commit. Nothing is queued
 * unless the commit says true. */
bool sl_begin(SlCore *c, int f, size_t most);
void sl_add(SlCore *c, const char *s, size_t n);
void sl_adds(SlCore *c, const char *s);
void sl_addf(SlCore *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
bool sl_commit(SlCore *c, uint32_t now);
/* What waits for a file goes (a record the card cut short must not land in the next part). */
void sl_discard(SlCore *c, int f);

uint32_t sl_waiting(const SlCore *c, int f);    /* bytes queued */
uint32_t sl_free(const SlCore *c, int f);       /* bytes a record can still take */
bool sl_settled(const SlCore *c);               /* nothing queued, nothing unsynced */

/* One piece of card work: a write (at most SL_CHUNK bytes) or an fsync. all: write
 * whatever waits and sync at once (a sync or an eject asked for). */
int sl_step(SlCore *c, uint32_t now, bool all);
/* Every open file synced and closed (a clean stop). */
void sl_close_all(SlCore *c);
/* The card's volume is gone: the handles are dropped, not used. */
void sl_forget_all(SlCore *c);

/* ------------------------------------------------------------ formatting */
/* Text built in place; past cap it stops and says so (over). */
struct SlBuf {
    char *p;
    size_t cap, n;
    bool over;
};
void sb_init(SlBuf *b, char *p, size_t cap);
void sb_raw(SlBuf *b, const char *s, size_t n);
void sb_str(SlBuf *b, const char *s);
void sb_f(SlBuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_csv(SlBuf *b, const char *s);       /* one CSV field, quoted as WiGLE's app quotes one; control bytes and
                                             * bytes that are not UTF-8 as '?' */
void sb_json(SlBuf *b, const char *s);      /* a JSON string's body: quotes, backslashes, control bytes escaped */
void sb_xml(SlBuf *b, const char *s);       /* XML text: & < > " ' */
void sb_iso(SlBuf *b, int64_t unixMs);      /* 2026-11-12T13:45:00.123Z; nothing for 0 (no clock) */
void sb_wigle_time(SlBuf *b, int64_t unixS);/* 2026-11-12 13:45:00 */
void sb_coord(SlBuf *b, double v);          /* 7 decimals, trailing zeros kept */

void sl_civil(int64_t unixS, int *y, int *mo, int *d, int *h, int *mi, int *s);
double sl_dist_m(double la1, double lo1, double la2, double lo2);

/* -------------------------------------------------------------- WiGLE */
/* The first two lines of a WiGLE CSV 1.6 file (api.wigle.net/csvFormat.html): the pre-header
 * and the 14 columns, as WiGLE's Android app writes them (release: this build). */
void sl_wigle_head(char *out, size_t n, const char *release);
struct SlWigle {
    bool ble;                       /* else Wi-Fi */
    const uint8_t *mac;             /* 6 bytes, most significant first */
    const char *name;               /* SSID, BLE name */
    uint8_t sec;                    /* rb_wardrive's: 0 open, 1 WEP, 2 WPA, 3 WPA2, 4 WPA3, 5 WPA2/WPA3, 255 unknown */
    uint8_t wcap;                   /* bit 8 WPS */
    uint8_t ch;
    int8_t rssi;
    double lat, lon;
    float acc, alt;
    int64_t unixS;
    uint16_t mfr;                   /* BLE: the manufacturer's company ID (0: none) */
};
/* AuthMode in Android's capability tags, as WiGLE's app writes it: "[WPA2-PSK-CCMP][WPS][ESS]",
 * "[ESS]" open, "" unknown; BLE "Misc [LE]". */
void sl_wigle_auth(char *out, size_t n, bool ble, uint8_t sec, uint8_t wcap);
/* A Wi-Fi channel's centre frequency, MHz (2.4 GHz, 5 GHz, Japan's 4.9 GHz); 0 for none. */
int sl_wifi_mhz(unsigned ch);
/* One row with its newline (14 columns): its length, 0 when it does not fit. */
int sl_wigle_row(char *out, size_t cap, const SlWigle &w);

/* ------------------------------------------------------------- JSON in */
/* A field of a flat JSON object (the C5's lines): a string, unescaped ("\uXXXX" as
 * '?'), or a number. False when it is not there. */
bool sl_jstr(const char *j, size_t len, const char *key, char *out, size_t n);
bool sl_jnum(const char *j, size_t len, const char *key, double *v);

/* --------------------------------------------------------------- names */
/* "0007" -> 7; anything else 0. */
int sl_session_num(const char *name);
/* A name the console may ask for, as a path under root: "log/0007" or "log/0007/wigle.csv"
 * (letters, digits, '.', '-', '_'; no ".."). isDir says which it was. */
bool sl_log_path(const char *name, const char *root, char *out, size_t n, bool *isDir);

/* ------------------------------------------------------------- flights */
/* A flight: one drone heard without a gap of SL_FL_GAP_MS (drone-mesh-mapper's 60 s
 * staleThreshold). Nothing is capped: as many flights at once as there are drones, and
 * every point of a path (each one 3 m from the last: a hovering drone's GPS noise is not a
 * path) in PSRAM that grows with it. drones.csv has every report whatever the path keeps. */
#define SL_FL_GAP_MS 60000UL

/* One Remote ID report, decoded (rid.cpp's wire body; 0,0 = no position). */
struct SlDrone {
    char mac[18], id[21], op[21], desc[24], node[7];
    uint8_t has, src, status, uaType, idType, opLoc;
    int8_t rssi;
    double lat, lon, plat, plon;
    float alt, altBaro, hagl, spd, vspd, hdg, palt;
};
#define SL_H_BASIC 1
#define SL_H_LOC   2
#define SL_H_SYS   4
#define SL_H_OP    8
#define SL_H_SELF  16

struct SlPt { int32_t lat, lon; };

/* Memory for the flights (PSRAM on the Recon): realloc and free. */
struct SlMem {
    void *(*grow)(void *p, size_t n);
    void (*free)(void *p);
};

struct SlFlight {
    bool used;                      /* in the air, or over and its KML not on the card yet */
    bool ended;
    uint16_t num;                   /* the session's flight number, from 1 */
    uint32_t endSeq;                /* the order flights ended in */
    char mac[18], id[21], op[21], desc[24];
    char macs[3][18];               /* other addresses with the same serial */
    char nodes[4][7];               /* who heard it */
    uint8_t uaType, idType, nmacs, nnodes;
    uint32_t firstMs, lastMs, reports;
    int64_t firstUtc, lastUtc;      /* ms, 0 = no clock then */
    bool hasPos, hasPilot;
    double lat0, lon0, lat1, lon1, plat, plon;
    double alat, alon;              /* where the distance flown was last added from */
    float maxAlt, maxHagl, maxSpd, dist, maxFromPilot;
    bool altSeen, haglSeen;
    int8_t rssiMin, rssiMax;
    SlPt *pts;                      /* the path */
    uint32_t npts, ptsCap;
    SlPt *pp;                       /* the pilot's path */
    uint32_t npp, ppCap;
    uint32_t lost;                  /* points no memory was left for */
};

struct SlFlights {
    const SlMem *mem;
    SlFlight **f;
    uint32_t n, cap;                /* flights made (each reused once done), room for */
    uint16_t next;                  /* the next flight number */
    uint32_t endSeq;
};

void sl_flights_init(SlFlights *t, const SlMem *mem);
/* A report into its flight: the same address, or the same serial on another address,
 * heard within SL_FL_GAP_MS; else a new flight. nullptr only when memory ran out. */
SlFlight *sl_flight_add(SlFlights *t, const SlDrone &d, uint32_t now, int64_t utcMs);
/* A flight in the air quiet for SL_FL_GAP_MS (any one, with all): marked ended. */
SlFlight *sl_flight_end_due(SlFlights *t, uint32_t now, bool all);
/* The ended flight waiting longest for its KML; nullptr none. */
SlFlight *sl_flight_waiting(SlFlights *t);
/* Its KML is on the card: its memory goes, its slot is free again. */
void sl_flight_done(SlFlights *t, SlFlight *f);
int sl_flights_up(const SlFlights *t);      /* in the air */
int sl_flights_ending(const SlFlights *t);  /* over, KML still to write */

const char *sl_ua_name(uint8_t t);          /* ASTM F3411 UA type */
/* flights.csv row (newline included): its length, 0 when it does not fit. */
int sl_flight_row(char *out, size_t cap, const SlFlight &f, const char *alias, const char *faaMake,
                  const char *faaModel, const char *faaStatus);

/* flights.kml: one folder a flight (its path, start, end, the pilot's path and place, and
 * what Remote ID said as ExtendedData), put a piece at a time as the queue takes it, so a
 * path of any length goes in; the file's footer waits until the folder is whole. A folder
 * starts only once the one before is on the card. */
void sl_kml_head(char *out, size_t n, const char *session);
const char *sl_kml_foot(void);
#define SL_KML_PIECE 1536            /* the most one piece of a folder is */
struct SlKml {
    SlFlight *f;                    /* the flight being written, nullptr none */
    char *buf;                      /* SL_KML_PIECE bytes to build a piece in (PSRAM on the Recon) */
    char alias[33];
    uint8_t stage;
    uint32_t i;
};
void sl_kml_begin(SlCore *c, SlKml *k, SlFlight *f, const char *alias);
/* As much as the queue takes now: true once the folder is on the card (k->f is nullptr).
 * A folder the card cut short (a failure, another card) starts again on its own. */
bool sl_kml_step(SlCore *c, SlKml *k, uint32_t now);

/* ---------------------------------------------------------------- rows */
/* Each file's row with its newline, in its header's columns: the length, 0 when it does
 * not fit. utcMs 0 (no clock yet) leaves the time empty; up is ms since boot. */
struct SlHere {
    bool ok;
    double lat, lon;
    float acc;
};
/* drones.csv; faaJson is drone-mesh-mapper's faa_data ("{}" when none); rx where the Recon was. */
int sl_drone_row(char *out, size_t cap, const SlDrone &d, int64_t utcMs, uint32_t up, unsigned flight,
                 const char *alias, const char *faaJson, const SlHere &rx);
/* detections.csv; desc loses the mesh's "[mesh XXXXXX]" (the node has its column); pos says
 * whose position h is ("phone", "onboard", "node", ""). */
int sl_det_row(char *out, size_t cap, int64_t utcMs, uint32_t up, bool update, const char *node, const char *mac,
               const char *alias, uint8_t type, const char *match, const char *desc, int rssi, bool wifi, bool muted,
               const SlHere &h, const char *pos);
const char *sl_det_type(uint8_t t);         /* "OUI" "MAC" ... as the detection lines say it */
int sl_node_row(char *out, size_t cap, int64_t utcMs, uint32_t up, const char *node, const char *alias, bool self,
                double lat, double lon, float acc, unsigned sats, const char *src);
int sl_fpv_row(char *out, size_t cap, int64_t utcMs, uint32_t up, bool lock, const char *ch, unsigned mhz,
               unsigned level, const SlHere &h);
/* probes.csv from the C5's DEV line ({"t":"wifi","mac",...,"kind":"probe","ssid"}). */
int sl_probe_row(char *out, size_t cap, int64_t utcMs, uint32_t up, const char *json, size_t len, const SlHere &h);
int sl_event_row(char *out, size_t cap, int64_t utcMs, uint32_t up, const char *event, const char *detail);
/* A JSON object (the console's "WD {...}", the C5's sensor line) as a JSONL record with
 * fields put first (each ending in a comma: "\"up\":5,"). False when it is not a whole,
 * non-empty object, or there is no room. */
bool sl_put_json(SlCore *c, int f, const char *line, size_t len, const char *fields, uint32_t now);
