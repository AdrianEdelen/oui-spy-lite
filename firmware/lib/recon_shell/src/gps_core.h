/*
 * gps_core.h - the onboard GPS receiver's NMEA, read where it is wired: on the C5 (sky-spy-c5's
 * GPS, its loop feeds it the port's bytes). No Arduino and no ESP-IDF, so the host tests
 * (test/host/gps_test.cpp) run it on the receiver's own sentences.
 *
 * The board's SAM-M10Q sends NMEA on the C5's GPIO24 at 9600 baud, its default. There is no wire
 * back to it, so it keeps its defaults, and its backup supply is the C5's 3V3: every power-on
 * starts it cold (a C5 restart does not: the receiver runs on). Each second (an epoch) it sends
 * RMC, VTG, GGA, GSA (one per system), GSV (a few per system) and GLL, in that order.
 *
 * A sentence counts only whole: begun by '$', under 100 characters, its *hh checksum there and
 * right. One that ran into the next (bytes lost while the C5 was busy) is dropped, never read in
 * part. RMC says whether there is a fix (A, its mode not N, E (a guess run on from the last fix),
 * M or S), with the position, speed, course and time (UTC). It waits for that second's GGA, so
 * the line carries that second's satellites, HDOP and quality, and goes without it when none
 * comes within 600 ms (at 9600 the receiver drops a sentence now and then). A receiver that sends
 * GGA first is matched by the time the two carry. A fix goes to the display once, as it lands,
 * with its age (from when its RMC began to arrive, the bytes still waiting behind it counted:
 * a backlog read in one go is not taken for new), and is never sent again later as if new.
 * Between fixes, a line every 2 s: {"gps":0,...} once no whole sentence has come for 5 s (not in
 * the port's first 3 s), else {"fix":0,...} with what the receiver has while it looks.
 *
 *   {"fix":1,"lat","lon","sats","hdop","spd","crs","q","dim","age","utc","inview","trk","cn0","mrst","bad"}
 *   {"fix":0,"sats","q","dim","inview","trk","cn0","mrst","bad"}
 *   {"gps":0,"bytes","baud","bad"}
 *
 * "crs" is -1 when the receiver gives none (standing, it leaves it empty). "q" is GGA's quality
 * (0 none, 1 GPS, 2 DGPS/SBAS, 4/5 RTK, 6 estimated), "dim" GSA's (1 none, 2 2D, 3 3D), each 0
 * when not heard for 3 s. "utc" is the fix's time carried on to the line (the display's
 * wardriver stamps sightings with it, its clock takes it). "inview" is the satellites in view,
 * "trk" those it hears, "cn0" the best one's signal in dBHz (under about 25 it hears the sky
 * through a roof). "mrst" counts the receiver's starts while the C5 listened (its "u-blox AG"
 * banner after the port's first 3 s: its supply dipped, and it starts cold again). "bad" counts
 * sentences dropped since the C5 started. The rate is tried at 9600, then 38400, only while bytes
 * come that make no sentence: silence is not a wrong rate.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GPS_LINE     100
#define GPS_GGA_MS   600u      /* an RMC waits this long for its GGA */
#define GPS_IDLE_MS  2000u     /* a line this often while no fix goes */
#define GPS_QUIET_MS 5000u     /* no whole sentence this long: {"gps":0} */
#define GPS_OPEN_MS  3000u     /* the port's first seconds: no {"gps":0}, no restart counted */
#define GPS_FRESH_MS 1500u     /* a fix older than this is not sent as one */
#define GPS_HEARD_MS 3000u     /* GGA's quality and HDOP, GSA's 2D/3D older than this count as not heard */
#define GPS_HOLD_MS  10000u    /* the counts (in view, heard, used, the best signal) kept this long: at 9600
                                * baud the receiver drops whole sentences, and a count gone 0 between two of
                                * them read "1, 0, 3, 0" on the screen (the user, 2026-12-09) */
#define GPS_JUNK     600u      /* bytes with no whole sentence among them (3 s on): the other rate */

enum { GPS_GP, GPS_GL, GPS_GA, GPS_GB, GPS_GQ, GPS_GI, GPS_NSYS };   /* GSV's systems */

typedef struct {
    uint8_t inview, trk, best;                  /* the last whole series */
    uint8_t aTrk, aBest, next;                  /* the series coming in */
    uint32_t ms;
} gps_sys_t;

typedef struct {
    uint32_t openMs, heardMs, lineMs, tryMs, baud, bytes, junk, bad;
    int mrst;
    char line[GPS_LINE];
    int n;
    bool skip;                                  /* the rest of an overlong line goes */
    bool pend, ready, pfix;                     /* this second's RMC, waiting for its GGA */
    uint32_t pMs;
    double plat, plon, putc;
    float pspd, pcrs;
    bool fix;                                   /* the last fix */
    uint32_t fixMs;
    double lat, lon, utc;
    float spd, crs;
    int sats, q, dim;                           /* GGA, GSA */
    float hdop;
    uint32_t ggaMs, gsaMs;
    char ggaT[12];                              /* GGA's time, to find its RMC */
    char rmcT[12], date[8];                     /* the last RMC's time and date */
    char sentT[12];                             /* a second already sent from its GGA alone */
    float mSpd, mCrs;                           /* the last RMC fix's speed and course, and when */
    uint32_t mMs;
    gps_sys_t sys[GPS_NSYS];
} gps_rx_t;

/* The port opened at 9600 baud at `now`. */
static inline void gps_rx_init(gps_rx_t *r, uint32_t now)
{
    memset(r, 0, sizeof(*r));
    r->baud = 9600;
    r->hdop = 99;
    r->openMs = now;
}

static inline double gps_deg(const char *v, const char *hemi)
{
    if (!v[0]) return 0;
    double x = atof(v);
    int d = (int)(x / 100);
    double deg = d + (x - d * 100) / 60.0;
    return (hemi[0] == 'S' || hemi[0] == 'W') ? -deg : deg;
}

static inline bool gps_digit(char c) { return c >= '0' && c <= '9'; }

/* RMC's time (hhmmss.ss) and date (ddmmyy) as seconds since 1970; 0 when either is missing. */
static inline double gps_utc(const char *t, const char *d)
{
    if (strlen(t) < 6 || strlen(d) != 6) return 0;
    for (int i = 0; i < 6; ++i)
        if (!gps_digit(t[i]) || !gps_digit(d[i])) return 0;
    int hh = (t[0] - '0') * 10 + t[1] - '0', mi = (t[2] - '0') * 10 + t[3] - '0';
    double ss = atof(t + 4);
    int dd = (d[0] - '0') * 10 + d[1] - '0', mo = (d[2] - '0') * 10 + d[3] - '0';
    int y = 2000 + (d[4] - '0') * 10 + d[5] - '0';
    if (mo < 1 || mo > 12 || dd < 1 || dd > 31 || hh > 23 || mi > 59) return 0;
    /* days since 1970-01-01 (Howard Hinnant's days_from_civil) */
    y -= mo <= 2;
    int era = y / 400, yoe = y - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + dd - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = (long)era * 146097 + doe - 719468;
    return days * 86400.0 + hh * 3600 + mi * 60 + ss;
}

static inline int gps_hex(char c)
{
    return gps_digit(c) ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* A whole sentence cut into its fields, f[0] its talker and type ("GNRMC"); 0 when it is not one. */
static inline int gps_fields(char *l, char **f, int max)
{
    size_t len = strlen(l);
    if (len < 9 || l[0] != '$' || l[len - 3] != '*') return 0;
    int hi = gps_hex(l[len - 2]), lo = gps_hex(l[len - 1]);
    if (hi < 0 || lo < 0) return 0;
    uint8_t c = 0;
    for (size_t i = 1; i < len - 3; ++i) c ^= (uint8_t)l[i];
    if (c != (uint8_t)(hi << 4 | lo)) return 0;
    l[len - 3] = 0;
    int nf = 0;
    for (char *q = l + 1; nf < max;) {
        f[nf++] = q;
        q = strchr(q, ',');
        if (!q) break;
        *q++ = 0;
    }
    return nf;
}

static inline bool gps_heard(uint32_t ms, uint32_t now) { return ms && now - ms < GPS_HEARD_MS; }
static inline bool gps_held(uint32_t ms, uint32_t now) { return ms && now - ms < GPS_HOLD_MS; }

/* RMC: a new second. Whether it has a fix, and the fix, wait for its GGA. `at`: when it began to
 * arrive. */
static inline void gps_rmc(gps_rx_t *r, char **f, int nf, uint32_t now, uint32_t at)
{
    if (nf < 10) return;
    snprintf(r->rmcT, sizeof(r->rmcT), "%s", f[1]);
    if (strlen(f[9]) == 6) snprintf(r->date, sizeof(r->date), "%s", f[9]);
    if (f[1][0] && !strcmp(f[1], r->sentT)) return;   /* sent already, from its GGA */
    r->pend = true;
    r->ready = f[1][0] && !strcmp(f[1], r->ggaT) && now - r->ggaMs < 900;   /* a receiver that sends GGA first */
    r->pfix = false;
    r->pMs = at;
    bool a = f[2][0] == 'A' && f[3][0] && f[5][0];
    if (a && nf >= 13 && f[12][0]) a = strchr("ADFRP", f[12][0]) != NULL;
    if (!a) return;
    double la = gps_deg(f[3], f[4]), lo = gps_deg(f[5], f[6]);
    if (!(la >= -90 && la <= 90 && lo >= -180 && lo <= 180) || (la == 0 && lo == 0)) return;
    r->pfix = true;
    r->plat = la, r->plon = lo;
    r->pspd = (float)(atof(f[7]) * 0.514444);   /* knots -> m/s */
    r->pcrs = f[8][0] ? (float)atof(f[8]) : -1;
    r->putc = gps_utc(f[1], f[9]);
    r->mSpd = r->pspd, r->mCrs = r->pcrs, r->mMs = at;
}

static inline void gps_gga(gps_rx_t *r, char **f, int nf, uint32_t now, uint32_t at)
{
    if (nf < 9) return;
    r->q = atoi(f[6]);
    r->sats = atoi(f[7]);
    r->hdop = f[8][0] ? (float)atof(f[8]) : 99;
    r->ggaMs = now;
    snprintf(r->ggaT, sizeof(r->ggaT), "%s", f[1]);
    if (r->pend) {
        r->ready = true;                        /* this second's RMC, with this second's satellites */
        return;
    }
    /* Its RMC lost: the SAM-M10Q's four systems' sentences overrun 9600 baud, and it drops whole
     * ones, RMC among them; GGA has the place too. Without this a second went with no fix, and the
     * Recon's last stood for seconds behind a moving car ("plotting way off ... intermittently",
     * the user, 2026-12-09). No speed or course: those are RMC's. */
    if (nf < 7 || !f[1][0] || !strcmp(f[1], r->rmcT) || !strcmp(f[1], r->sentT)) return;
    if (!(r->q >= 1 && r->q <= 5) || !f[2][0] || !f[4][0]) return;
    double la = gps_deg(f[2], f[3]), lo = gps_deg(f[4], f[5]);
    if (!(la >= -90 && la <= 90 && lo >= -180 && lo <= 180) || (la == 0 && lo == 0)) return;
    snprintf(r->sentT, sizeof(r->sentT), "%s", f[1]);
    r->pend = r->ready = r->pfix = true;
    r->pMs = at;                                /* when it began to arrive, as an RMC's (a backlog read late is old) */
    r->plat = la, r->plon = lo;
    /* the last RMC's speed and course while that is 2 s old at most: without them the heading's north
     * and the run-on lost every second an RMC went missing */
    bool m = r->mMs && at - r->mMs <= 2000;
    r->pspd = m ? r->mSpd : -1, r->pcrs = m ? r->mCrs : -1;
    /* the date is the last RMC's: a GGA from after midnight (its time under that RMC's) would put the
     * clock back a day, so no time with it then */
    r->putc = r->date[0] && strcmp(f[1], r->rmcT) > 0 ? gps_utc(f[1], r->date) : 0;
}

static inline void gps_gsa(gps_rx_t *r, char **f, int nf, uint32_t now)
{
    int m = nf >= 3 ? atoi(f[2]) : 0;
    if (m >= 1 && m <= 3) r->dim = m, r->gsaMs = now;
}

static inline int gps_system(const char *t)
{
    static const char k[GPS_NSYS][3] = { "GP", "GL", "GA", "GB", "GQ", "GI" };
    if (t[0] == 'B' && t[1] == 'D') return GPS_GB;
    for (int i = 0; i < GPS_NSYS; ++i)
        if (t[0] == k[i][0] && t[1] == k[i][1]) return i;
    return -1;
}

/* GSV, a series per system: in view, heard (a C/N0 given), the best signal. A series missing a
 * piece does not count. */
static inline void gps_gsv(gps_rx_t *r, char **f, int nf, uint32_t now)
{
    int k = gps_system(f[0]);
    if (k < 0 || nf < 4) return;
    gps_sys_t *g = &r->sys[k];
    int msgs = atoi(f[1]), msg = atoi(f[2]);
    if (msg == 1) g->aTrk = 0, g->aBest = 0, g->next = 1;
    if (msg < 1 || msg != g->next) {
        /* a part lost at 9600 (often, in a car): what the series had so far still counts, else
         * "heard" read 0 beside 6 in use (the user, 2026-12-09) */
        if (g->next > 1 && g->aTrk) g->trk = g->aTrk, g->best = g->aBest, g->ms = now;
        g->next = 0;
        return;
    }
    g->next = (uint8_t)(msg + 1);
    for (int i = 4; i + 3 < nf; i += 4) {       /* id, elevation, azimuth, C/N0; then the signal's id */
        int cn = f[i + 3][0] ? atoi(f[i + 3]) : 0;
        if (cn <= 0 || cn > 99) continue;
        g->aTrk++;
        if (cn > g->aBest) g->aBest = (uint8_t)cn;
    }
    if (msg == msgs) {
        int v = atoi(f[3]);
        g->inview = (uint8_t)(v < 0 ? 0 : v > 99 ? 99 : v);
        g->trk = g->aTrk, g->best = g->aBest, g->ms = now;
    }
}

/* A line came whole; `waiting`: the bytes still in the port's buffer behind it. */
static inline void gps_sentence(gps_rx_t *r, uint32_t now, uint32_t waiting)
{
    char *f[24];
    uint32_t len = (uint32_t)strlen(r->line) + 2;   /* with its \r\n */
    int nf = gps_fields(r->line, f, 24);
    if (!nf) {
        r->bad++;
        return;
    }
    r->heardMs = now;
    r->junk = 0;
    if (strlen(f[0]) != 5) return;              /* $PUBX and the like */
    const char *t = f[0] + 2;
    if (!strcmp(t, "RMC")) gps_rmc(r, f, nf, now, now - (waiting + len) * 10000u / r->baud);
    else if (!strcmp(t, "GGA")) gps_gga(r, f, nf, now, now - (waiting + len) * 10000u / r->baud);
    else if (!strcmp(t, "GSA")) gps_gsa(r, f, nf, now);
    else if (!strcmp(t, "GSV")) gps_gsv(r, f, nf, now);
    else if (!strcmp(t, "TXT") && nf >= 5 && strstr(f[4], "u-blox AG") && now - r->openMs > GPS_OPEN_MS) r->mrst++;
}

/* One byte from the port; `waiting`: the bytes still in its buffer behind this one. */
static inline void gps_rx_byte(gps_rx_t *r, char c, uint32_t now, uint32_t waiting)
{
    r->bytes++;
    r->junk++;
    if (c == '$') {                             /* a sentence starts: one cut short before it is lost */
        if (r->n && !r->skip) r->bad++;
        r->n = 0;
        r->skip = false;
    } else if (c == '\r') {
        return;
    } else if (c == '\n') {
        if (r->n && !r->skip) {
            r->line[r->n] = 0;
            gps_sentence(r, now, waiting);
        }
        r->n = 0;
        r->skip = false;
        return;
    }
    if (r->skip) return;
    if (r->n >= GPS_LINE - 1) {                 /* longer than NMEA's: bytes went missing; all of it goes */
        r->skip = true;
        r->bad++;
        return;
    }
    r->line[r->n++] = c;
}

/* The line for the display, as things stand: its length in out, 0 when it does not fit. */
static inline int gps_rx_line(gps_rx_t *r, uint32_t now, char *out, size_t cap)
{
    int n, inview = 0, trk = 0, cn0 = 0;
    for (int i = 0; i < GPS_NSYS; ++i)
        if (gps_held(r->sys[i].ms, now)) {
            inview += r->sys[i].inview;
            trk += r->sys[i].trk;
            if (r->sys[i].best > cn0) cn0 = r->sys[i].best;
        }
    /* GGA's satellites, quality and HDOP held GPS_HOLD_MS, fix or not: a GGA lost for 3 s sent "0 used, HDOP
     * 99" beside a fix, and the S3 made that fix 495 m wide (the app then threw it away and held off the
     * phone's GPS: a stack, then a jump) */
    bool gga = gps_held(r->ggaMs, now);
    int sats = gga ? r->sats : 0, q = gga ? r->q : 0, dim = gps_held(r->gsaMs, now) ? r->dim : 0;
    if (sats > trk) trk = sats;                  /* a satellite in the fix is one it hears */
    if (trk > inview) inview = trk;
    r->lineMs = now;
    if (!r->heardMs || now - r->heardMs > GPS_QUIET_MS)
        /* bytes: anything at all on the pin (a wrong rate vs nothing) */
        n = snprintf(out, cap, "{\"gps\":0,\"bytes\":%lu,\"baud\":%lu,\"bad\":%lu}", (unsigned long)r->bytes,
                     (unsigned long)r->baud, (unsigned long)r->bad);
    else if (r->fix && now - r->fixMs < GPS_FRESH_MS) {
        uint32_t age = now - r->fixMs;
        char utc[32] = "";
        if (r->utc > 0) snprintf(utc, sizeof(utc), ",\"utc\":%.2f", r->utc + age / 1000.0);
        n = snprintf(out, cap,
                     "{\"fix\":1,\"lat\":%.7f,\"lon\":%.7f,\"sats\":%d,\"hdop\":%.1f,\"spd\":%.2f,\"crs\":%.1f,\"q\":%d,\"dim\":%d,"
                     "\"age\":%lu%s,\"inview\":%d,\"trk\":%d,\"cn0\":%d,\"mrst\":%d,\"bad\":%lu}",
                     r->lat, r->lon, sats, gga ? r->hdop : 99.0, r->spd, r->crs, q, dim, (unsigned long)age, utc, inview,
                     trk, cn0, r->mrst, (unsigned long)r->bad);
    } else
        n = snprintf(out, cap, "{\"fix\":0,\"sats\":%d,\"q\":%d,\"dim\":%d,\"inview\":%d,\"trk\":%d,\"cn0\":%d,\"mrst\":%d,\"bad\":%lu}",
                     sats, q, dim, inview, trk, cn0, r->mrst, (unsigned long)r->bad);
    return n > 0 && (size_t)n < cap ? n : 0;
}

/* After a pass's bytes: the line for the display when one is due (its length; 0 none), and in
 * *baud a rate to try next (0: keep this one). */
static inline int gps_rx_tick(gps_rx_t *r, uint32_t now, char *out, size_t cap, uint32_t *baud)
{
    int n = 0;
    *baud = 0;
    if (r->ready || (r->pend && now - r->pMs >= GPS_GGA_MS)) {
        r->pend = r->ready = false;
        r->fix = r->pfix;
        if (r->fix) {
            r->fixMs = r->pMs;
            r->lat = r->plat, r->lon = r->plon;
            r->spd = r->pspd, r->crs = r->pcrs, r->utc = r->putc;
        }
        n = gps_rx_line(r, now, out, cap);
    } else if (now - r->lineMs >= GPS_IDLE_MS && now - r->openMs >= GPS_OPEN_MS) {
        n = gps_rx_line(r, now, out, cap);
    }
    /* the wrong rate: bytes that make no sentence (silence is not that: no change) */
    if (r->junk > GPS_JUNK && now - r->heardMs > 3000 && now - r->tryMs > 3000) {
        r->tryMs = now;
        r->junk = 0;
        r->baud = r->baud == 9600 ? 38400 : 9600;
        *baud = r->baud;
    }
    return n;
}
