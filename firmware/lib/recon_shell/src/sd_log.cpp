/**
 * sd_log.cpp - the card log on the Recon (sd_log.h): its settings, the card's state,
 * what each finder hands it, the console verbs and the LOGS screen's values. The
 * queues, the writer, the formats and the flights are sd_log_core.cpp.
 *
 * Everything here runs in the shell loop (the producers too: rb_wardrive's wdLoop,
 * rid.cpp's reports, the DASH feeds, the C5's lines), so nothing needs a lock but
 * the SPI bus, which every card call takes (io_*).
 */
#include "sd_log.h"
#include "sd_log_core.h"
#include "ms_time.h"

#include <Preferences.h>
#include <dirent.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "map_tiles.h"
#include "mode_ctl.h"
#include "rb_capture.h"
#include "rb_dash.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "rb_wardrive.h"
#include "rid.h"
#include "rid_faa.h"
#include "sensors.h"
#include "shell.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#define SD_ROOT     "/sd"
#define LOG_ROOT    SD_ROOT "/log"
#define GAP_MS      20UL                       /* between two pieces of card work, unless a queue fills */
#define SLOW_US     25000UL                    /* a piece of card work this slow ... */
#define REST_MS     250UL                      /* ... rests the card this long: the loop and the phone first */
#define HOLD_MS     3000UL                     /* the longest the MAP moving holds it */
#define SPACE_MS    30000UL
#define LOW_BYTES   (8ull * 1024 * 1024)       /* free space kept: below it logging stops */
#define DROP_MS     60000UL
#define WAIT_MAX    64                         /* flights over whose KML waits on a card that is gone */
#define RIDS_N      12

extern "C" const char FW_BUILD[];

/* Each file's queue (KB of PSRAM): what can wait while the card is slow or out. The
 * wardrive ones take the most; a KML folder goes in pieces of at most SL_KML_PIECE. */
static const uint16_t k_ringKb[SLF_N] = { 24, 48, 16, 4, 8, 8, 8, 2, 8, 8, 4 };

static const char *const k_kname[LK_N] = { "wigle", "wardrive", "drones", "detections", "nodes", "fpv", "probes", "sensors" };
static const char *const k_klabel[LK_N] = { "WIGLE CSV", "WARDRIVE", "DRONES", "DETECTIONS", "MESH NODES", "FPV", "PROBES", "SENSORS" };

enum : uint8_t { CARD_WAIT, CARD_NONE, CARD_OK, CARD_FULL, CARD_ERROR, CARD_EJECTED };
static const char *const k_card[] = { "waiting", "none", "ok", "full", "error", "ejected" };

struct RidSeen { char mac[18]; uint32_t sum, ms; };

enum : uint8_t { JOB_NONE, JOB_SESS, JOB_FILES, JOB_DEL };
struct Job {
    uint8_t kind;
    DIR *d;
    char dir[32];                               /* /sd/log or /sd/log/0007 */
    char name[12];                              /* log/0007 */
    int n;
    bool thenFiles;                             /* logfiles: the sessions, then this one's files */
};

/* All of it in PSRAM, the rows built in it too: nothing here takes internal RAM. */
struct Glue {
    SlCore c;
    SlFlights fl;
    SlKml kml;
    char kmlBuf[SL_KML_PIECE];
    char row[768];                              /* a row being built */
    char wigleHead[448];                       /* the WiGLE 1.6 pre-header and columns (about 330 bytes) */
    char kmlHead[200];
    bool on;
    uint16_t mask;
    uint8_t card;
    uint32_t gen;                               /* the card's mount the session is on */
    uint16_t session;
    bool started, clockWas, closing, ejecting, flushAll, renew, spaceKnown, resting;
    uint32_t nextOp, houseMs, spaceMs, retryAt, dropMs;
    uint8_t retries;
    uint64_t freeB, totalB;
    uint32_t wigleRows, wigleNoFix, wigleNoClock, flightsDone, kmlDropped;
    uint32_t maxOpUs, ops, slowOps, droppedSaid;
    uint32_t portSum;
    RidSeen rids[RIDS_N];
    char err[40];
    Job job;
};

static Glue *G;
static bool s_noMem;

/* ------------------------------------------------------------ the card */
/* Every call on the card holds the SPI bus (the LCD shares it); errno kept across. */
static int io_open(const char *p, int fl, int mode)
{
    shell_spi_lock();
    int r = open(p, fl & ~O_CREAT, mode), e = errno;
    /* IDF 4.4's FAT takes O_CREAT on its own as "open what is there" (only with O_APPEND,
     * O_TRUNC or O_EXCL does it make the file), so every log file failed with ENOENT on the
     * card while the host test, on a real POSIX, passed. A file that is not there yet is made
     * empty first (O_EXCL), then opened as asked: seeking and rewriting (the KML's footer)
     * still work, which O_APPEND would break. */
    if (r < 0 && e == ENOENT && (fl & O_CREAT)) {
        int c = open(p, O_WRONLY | O_CREAT | O_EXCL, mode);
        if (c >= 0) close(c);
        r = open(p, fl & ~O_CREAT, mode);
        e = errno;
    }
    shell_spi_unlock();
    errno = e;
    return r;
}
static ssize_t io_write(int fd, const void *b, size_t n)
{
    shell_spi_lock();
    ssize_t r = write(fd, b, n);
    int e = errno;
    shell_spi_unlock();
    errno = e;
    return r;
}
static ssize_t io_read(int fd, void *b, size_t n)
{
    shell_spi_lock();
    ssize_t r = read(fd, b, n);
    int e = errno;
    shell_spi_unlock();
    errno = e;
    return r;
}
static off_t io_lseek(int fd, off_t o, int w)
{
    shell_spi_lock();
    off_t r = lseek(fd, o, w);
    int e = errno;
    shell_spi_unlock();
    errno = e;
    return r;
}
static int io_fsync(int fd)
{
    shell_spi_lock();
    int r = fsync(fd), e = errno;
    shell_spi_unlock();
    errno = e;
    return r;
}
static int io_close(int fd)
{
    shell_spi_lock();
    int r = close(fd), e = errno;
    shell_spi_unlock();
    errno = e;
    return r;
}
static int io_mkdir(const char *p, int m)
{
    shell_spi_lock();
    int r = mkdir(p, (mode_t)m), e = errno;
    shell_spi_unlock();
    errno = e;
    return r;
}
static const SlIo k_io = { io_open, io_write, io_read, io_lseek, io_fsync, io_close, io_mkdir };

/* The flights' memory: PSRAM, growing with them. */
static void *mem_grow(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void mem_free(void *p) { heap_caps_free(p); }
static const SlMem k_mem = { mem_grow, mem_free };

static bool begin(void)
{
    if (G) return true;
    if (s_noMem) return false;
    size_t ring = 0;
    for (int i = 0; i < SLF_N; i++) ring += k_ringKb[i] * 1024u;
    Glue *g = (Glue *)heap_caps_calloc(1, sizeof(Glue), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *rb = (uint8_t *)heap_caps_malloc(ring, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!g || !rb) {
        heap_caps_free(g);
        heap_caps_free(rb);
        s_noMem = true;
        Serial.println("[LOG] no PSRAM for the card log: nothing is logged");
        return false;
    }
    size_t at = 0;
    for (int i = 0; i < SLF_N; i++) {
        g->c.f[i].q.b = rb + at;
        g->c.f[i].q.cap = k_ringKb[i] * 1024u;
        at += g->c.f[i].q.cap;
    }
    sl_init(&g->c, &k_io);
    sl_wigle_head(g->wigleHead, sizeof g->wigleHead, FW_BUILD);
    g->c.head[SLF_WIGLE] = g->wigleHead;
    g->c.head[SLF_KML] = g->kmlHead;
    g->c.foot[SLF_KML] = sl_kml_foot();
    sl_flights_init(&g->fl, &k_mem);
    g->kml.buf = g->kmlBuf;
    Preferences p;
    p.begin("sdlog", true);
    g->on = p.getBool("on", true);
    g->mask = p.getUShort("mask", 0xFFFF);
    p.end();
    g->card = CARD_WAIT;
    G = g;
    return true;
}

static void save(void)
{
    Preferences p;
    if (!p.begin("sdlog", false)) return;
    p.putBool("on", G->on);
    p.putUShort("mask", G->mask);
    p.end();
}

static int64_t utcMs(void)
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec < 1600000000 ? 0 : (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static bool kindOn(int k) { return G && ((G->mask >> k) & 1); }
static bool cardTakes(void)
{
    return G->card == CARD_WAIT || G->card == CARD_OK || G->card == CARD_ERROR || G->card == CARD_FULL;
}
/* A line of this kind is queued now: logging on, the kind on, a card (one not looked at yet
 * after power-up, a pulled or a full one too: its lines wait, and are counted once the
 * queue is full). */
static bool taking(int k) { return G && G->on && !G->closing && !G->ejecting && !G->renew && kindOn(k) && cardTakes(); }
static bool cardBusy(void) { return rb_cap_on() || modectl_card_busy() || map_dl_active(); }

static uint32_t fnv(const void *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u;
    return h;
}

/* ---------------------------------------------------------------- rows */
static SlHere here(GpsUse *use = nullptr)
{
    SlHere h;
    GpsUse u = GPS_USE_NONE;
    h.ok = gpsFix(h.lat, h.lon, h.acc, &u);
    if (use) *use = u;
    return h;
}

static void putRow(int f, const char *row, int n, uint32_t now)
{
    if (n > 0) sl_put(&G->c, f, row, (size_t)n, now);
    else G->c.f[f].dropped++;                   /* a row too long for its buffer: counted */
}

/* "utc" and "up" first in a JSONL record. */
static void jsonTime(SlBuf *b, uint32_t now)
{
    int64_t ms = utcMs();
    if (ms) {
        sb_str(b, "\"utc\":\"");
        sb_iso(b, ms);
        sb_str(b, "\",");
    }
    sb_f(b, "\"up\":%lu,", (unsigned long)now);
}

static void event(const char *what, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void event(const char *what, const char *fmt, ...)
{
    if (!G || !G->started || !cardTakes()) return;
    char d[180];
    va_list a;
    va_start(a, fmt);
    vsnprintf(d, sizeof d, fmt, a);
    va_end(a);
    char l[300];
    uint32_t now = millis();
    putRow(SLF_EVENTS, l, sl_event_row(l, sizeof l, utcMs(), now, what, d), now);
}

/* ---------------------------------------------------------------- flights */
/* A flight over: its flights.csv row now; its KML folder follows (kmlService). */
static void endFlight(SlFlight *f, uint32_t now)
{
    G->flightsDone++;
    if (!cardTakes()) return;
    const FaaRec *r = f->id[0] ? faa_get(f->id) : nullptr;
    bool found = r && r->state == FAA_FOUND;
    const char *st = found ? r->status : r && r->state == FAA_MISSING ? "not listed" : "";
    int n = sl_flight_row(G->row, sizeof G->row, *f, dash_alias(f->mac), found ? r->make : "", found ? r->model : "", st);
    putRow(SLF_FLIGHTS, G->row, n, now);
}

/* The flights over, one KML folder at a time: the next starts once the one before is on
 * the card. With no card to write to they wait; past WAIT_MAX the oldest's folder goes
 * (its flights.csv row and drones.csv points stay). */
static void kmlService(uint32_t now)
{
    SlKml &k = G->kml;
    if (!k.f) {
        SlFlight *w = sl_flight_waiting(&G->fl);
        if (!w) return;
        if (G->card != CARD_OK) {
            if (sl_flights_ending(&G->fl) > WAIT_MAX) {
                sl_flight_done(&G->fl, w);
                G->kmlDropped++;
            }
            return;
        }
        if (sl_waiting(&G->c, SLF_KML)) return;
        sl_kml_begin(&G->c, &k, w, dash_alias(w->mac));
    }
    SlFlight *f = k.f;
    if (sl_kml_step(&G->c, &k, now)) sl_flight_done(&G->fl, f);
}

/* Everything on the card: no line waiting or unsynced, no flight in the air or its KML to come. */
static bool allOnCard(void)
{
    return sl_settled(&G->c) && !G->kml.f && !sl_flights_up(&G->fl) && !sl_flights_ending(&G->fl);
}

/* ---------------------------------------------------------------- sessions */
static uint16_t nextSession(void)
{
    int best = 0;
    shell_spi_lock();
    if (DIR *d = opendir(LOG_ROOT)) {
        while (struct dirent *e = readdir(d)) {
            int n = sl_session_num(e->d_name);
            if (n > best) best = n;
        }
        closedir(d);
    }
    shell_spi_unlock();
    return (uint16_t)(best >= 9999 ? 9999 : best + 1);
}

/* The one whose folder was made ahead of the loop, on that mount; 0: none, or used. */
static uint16_t s_ahead;
static uint32_t s_aheadGen;
void sdlog_card_ahead(uint64_t freeb)
{
    Preferences p;
    p.begin("sdlog", true);
    const bool on = p.getBool("on", true);
    p.end();
    if (!on || freeb < LOW_BYTES) return;
    const uint16_t n = nextSession();
    char dir[32];
    snprintf(dir, sizeof dir, LOG_ROOT "/%04u", n);
    io_mkdir(LOG_ROOT, 0775);
    if (io_mkdir(dir, 0775)) return;            /* (the loop tries it again, and says what is wrong) */
    s_aheadGen = map_sd_gen();
    s_ahead = n;
}

static void newSession(void)
{
    G->session = s_ahead && s_aheadGen == map_sd_gen() ? s_ahead : nextSession();
    s_ahead = 0;
    char dir[32], s[8];
    snprintf(s, sizeof s, "%04u", G->session);
    snprintf(dir, sizeof dir, LOG_ROOT "/%s", s);
    sl_kml_head(G->kmlHead, sizeof G->kmlHead, s);
    sl_session(&G->c, dir);
    G->started = true;
    G->fl.next = 1;                             /* flights numbered from 1 each session */
    G->wigleRows = G->wigleNoFix = G->wigleNoClock = G->flightsDone = G->kmlDropped = 0;
    for (int i = 0; i < SLF_N; i++) G->c.f[i].lines = G->c.f[i].dropped = 0;
    G->droppedSaid = 0;
    G->clockWas = utcMs() != 0;
    char self[7];
    rbmesh_self_id(self);
    event("start", "session %s, firmware %s, node %s, wardrive boot %08lX, clock %s", s, FW_BUILD, self,
          (unsigned long)wdBoot(), G->clockWas ? "set" : "not set yet");
    Serial.printf("[LOG] logging to the card: log/%s\n", s);
}

static void printStatus(void);

/* The card is there (again): a session starts, or the one this boot goes on. */
static void startOrResume(uint32_t now)
{
    G->gen = map_sd_gen();
    uint64_t t = 0, f = 0;
    G->spaceKnown = map_sd_space(&t, &f);
    if (G->spaceKnown) G->totalB = t, G->freeB = f;
    G->spaceMs = now;
    bool back = G->card == CARD_ERROR || G->card == CARD_FULL || G->card == CARD_EJECTED;
    G->retries = 0;
    G->retryAt = 0;
    if (G->spaceKnown && f < LOW_BYTES) {
        G->card = CARD_FULL;
        snprintf(G->err, sizeof G->err, "card full");
        shell_toast("CARD FULL: NOTHING LOGGED", C_RED, 4000);
        Serial.printf("LOGERR {\"error\":\"card full\",\"errno\":%d,\"session\":\"\"}\n", ENOSPC);
        return;
    }
    G->card = CARD_OK;
    G->err[0] = 0;
    if (!G->started) {
        newSession();
    } else {
        sl_resume(&G->c);
        event("card", "back: session log/%04u goes on", G->session);
    }
    if (back) shell_toast("CARD BACK: LOGGING", C_ACCENT, 2500);
}

static void cardFailed(uint32_t now)
{
    bool full = G->c.state == SL_ST_FULL;
    int e = G->c.err;
    G->card = full ? CARD_FULL : CARD_ERROR;
    snprintf(G->err, sizeof G->err, "%s", full ? "card full" : strerror(e));
    shell_toast(full ? "CARD FULL: LOGS STOPPED" : "CARD LOST: LOGS PAUSED", C_RED, 4000);
    Serial.printf("LOGERR {\"error\":\"%s\",\"errno\":%d,\"session\":\"log/%04u\"}\n", G->err, e, G->session);
    G->retries = 0;
    G->retryAt = full ? 0 : now + 5000;      /* a pulled card: tried again (cardCheck) */
    G->closing = G->ejecting = false;        /* nothing more can be written out now */
}

static void cardCheck(uint32_t now)
{
    if (G->card == CARD_WAIT) {                 /* the first look: mounts the card if no one has */
        if (map_sd_busy()) return;              /* (the start's own mount is at it: the loop does not wait) */
        if (map_sd_ready()) startOrResume(now);
        else G->card = CARD_NONE;
        G->gen = map_sd_gen();
        return;
    }
    uint32_t gen = map_sd_gen();
    if (gen != G->gen) {                        /* mounted again (mapsd, log mount, a retry) */
        G->gen = gen;
        if (map_sd_ready()) startOrResume(now);
        else if (G->card != CARD_ERROR) G->card = CARD_NONE;
        return;
    }
    if (G->card != CARD_ERROR || !G->retryAt || (int32_t)(now - G->retryAt) < 0) return;
    if (cardBusy()) {                           /* a capture or a download has the card */
        G->retryAt = now + 10000;
        return;
    }
    static const uint32_t k_wait[] = { 30000, 120000, 300000 };
    G->retryAt = G->retries < 8 ? now + k_wait[G->retries < 2 ? G->retries : 2] : 0;
    G->retries++;
    Serial.printf("[LOG] mounting the card again (try %u)\n", G->retries);
    map_sd_remount();
    map_sd_ready();                             /* the next pass sees the new mount */
}

static uint32_t droppedAll(void)
{
    uint32_t d = 0;
    for (int i = 0; i < SLF_N; i++) d += G->c.f[i].dropped;
    return d;
}

/* Once a second. */
static void house(uint32_t now)
{
    bool clk = utcMs() != 0;
    if (clk && !G->clockWas) event("clock", "set at up %lu ms", (unsigned long)now);
    G->clockWas = clk;
    bool all = !kindOn(LK_DRONES) || !G->on || G->closing || G->ejecting || G->renew;
    while (SlFlight *f = sl_flight_end_due(&G->fl, now, all)) endFlight(f, now);
    if (G->card == CARD_OK && now - G->spaceMs >= SPACE_MS) {
        G->spaceMs = now;
        uint64_t t, f;
        if (map_sd_space(&t, &f)) {
            G->totalB = t, G->freeB = f, G->spaceKnown = true;
            if (f < LOW_BYTES) {
                event("card", "full: under %llu MB free, logging stops", LOW_BYTES >> 20);
                sl_close_all(&G->c);
                G->c.state = SL_ST_FULL;
                G->c.err = ENOSPC;
                cardFailed(now);
            }
        }
    }
    uint32_t d = droppedAll();
    if (d != G->droppedSaid && now - G->dropMs >= DROP_MS) {
        G->dropMs = now;
        event("dropped", "%lu lines lost in all (a queue was full)", (unsigned long)d);
        G->droppedSaid = d;
    }
}

static bool filling(void)
{
    for (int i = 0; i < SLF_N; i++)
        if (sl_waiting(&G->c, i) * 2 >= G->c.f[i].q.cap) return true;
    return false;
}

/* ------------------------------------------------------- listing, deleting */
static void jobStop(const char *why)
{
    Job &j = G->job;
    if (j.d) {
        shell_spi_lock();
        closedir(j.d);
        shell_spi_unlock();
    }
    j.d = nullptr;
    if (why) Serial.printf("ERR logfiles: %s\n", why);
    j.kind = JOB_NONE;
}

static bool jobOpen(uint8_t kind, const char *dir, const char *name)
{
    Job &j = G->job;
    j.kind = kind;
    strlcpy(j.dir, dir, sizeof j.dir);
    strlcpy(j.name, name, sizeof j.name);
    shell_spi_lock();
    j.d = kind == JOB_DEL ? nullptr : opendir(dir);
    shell_spi_unlock();
    return kind == JOB_DEL || j.d;
}

/* A few entries a pass, the bus free between them. */
static void jobStep(void)
{
    Job &j = G->job;
    if (j.kind == JOB_DEL) {                    /* one file a pass, then the directory */
        char p[80] = "";
        shell_spi_lock();
        if (DIR *d = opendir(j.dir)) {
            while (struct dirent *e = readdir(d))
                if (e->d_type != DT_DIR) {
                    snprintf(p, sizeof p, "%s/%s", j.dir, e->d_name);
                    break;
                }
            closedir(d);
        }
        bool ok = p[0] ? unlink(p) == 0 : rmdir(j.dir) == 0;
        shell_spi_unlock();
        if (p[0] && ok) {
            j.n++;
            return;
        }
        if (p[0]) Serial.printf("ERR logdel %s: a file would not go (%s)\n", j.name, p);
        else if (!ok) Serial.printf("ERR logdel %s: the directory would not go\n", j.name);
        else Serial.printf("OK logdel %s (%d files)\n", j.name, j.n);
        j.kind = JOB_NONE;
        return;
    }
    for (int k = 0; k < 4 && j.kind; k++) {
        if (!j.d) {
            j.kind = JOB_NONE;
            return;
        }
        char line[200] = "";
        shell_spi_lock();
        struct dirent *e = readdir(j.d);
        if (e && j.kind == JOB_SESS) {
            int s = sl_session_num(e->d_name);
            if (s && e->d_type == DT_DIR)
                snprintf(line, sizeof line, "LOGSESS {\"name\":\"log/%s\",\"now\":%d}\n", e->d_name,
                         G->started && s == G->session ? 1 : 0);
        } else if (e && e->d_type != DT_DIR && e->d_name[0] != '.') {
            char p[96];
            struct stat st;
            snprintf(p, sizeof p, "%s/%s", j.dir, e->d_name);
            if (!stat(p, &st)) {
                char nm[64];
                SlBuf b;
                sb_init(&b, nm, sizeof nm);
                sb_json(&b, e->d_name);
                snprintf(line, sizeof line, "LOGFILE {\"name\":\"%s/%s\",\"size\":%lu,\"mtime\":%lu}\n", j.name, nm,
                         (unsigned long)st.st_size, (unsigned long)st.st_mtime);
            }
        }
        shell_spi_unlock();
        if (line[0]) {
            Serial.print(line);                 /* the console can wait; the panel must not */
            j.n++;
        }
        if (e) continue;
        int n = j.n;
        bool then = j.kind == JOB_SESS && j.thenFiles;
        jobStop(nullptr);
        char dir[32], name[12];
        snprintf(dir, sizeof dir, LOG_ROOT "/%04u", G->session);
        snprintf(name, sizeof name, "log/%04u", G->session);
        if (then && jobOpen(JOB_FILES, dir, name)) {
            G->job.n = n;
            continue;
        }
        G->job.kind = JOB_NONE;
        Serial.printf("OK logfiles %d\n", n);
    }
}

static String logName(String a)
{
    a.trim();
    while (a.endsWith("/")) a = a.substring(0, a.length() - 1);
    if (a.startsWith("/sd/")) a = a.substring(4);
    return a.startsWith("log/") ? a : String("log/") + a;
}

static void startList(const String &rest)
{
    if (G->job.kind) jobStop("replaced by a new one");
    if (!map_sd_ready()) {
        Serial.println("ERR logfiles: no card");
        return;
    }
    G->job.n = 0;
    String a = rest;
    a.trim();
    if (!a.length()) {
        G->job.thenFiles = G->started;
        if (!jobOpen(JOB_SESS, LOG_ROOT, "")) {
            G->job.kind = JOB_NONE;
            Serial.println("OK logfiles 0 (no logs on the card)");
        }
        return;
    }
    String nm = logName(a);
    char path[48];
    bool isDir;
    if (!sl_log_path(nm.c_str(), SD_ROOT, path, sizeof path, &isDir) || !isDir) {
        Serial.println("ERR usage: logfiles [log/NNNN]");
        return;
    }
    G->job.thenFiles = false;
    if (!jobOpen(JOB_FILES, path, nm.c_str())) {
        G->job.kind = JOB_NONE;
        Serial.printf("ERR logfiles: no %s on the card\n", nm.c_str());
    }
}

static void startDel(const String &rest)
{
    String nm = logName(rest);
    char path[64];
    bool isDir;
    if (!rest.length() || !sl_log_path(nm.c_str(), SD_ROOT, path, sizeof path, &isDir)) {
        Serial.println("ERR usage: logdel log/NNNN | log/NNNN/<file>");
        return;
    }
    if (G->on && G->card == CARD_OK && G->started && sl_session_num(nm.substring(4, 8).c_str()) == G->session) {
        Serial.printf("ERR logdel: log/%04u is being written (log new first)\n", G->session);
        return;
    }
    if (!map_sd_ready()) {
        Serial.println("ERR logdel: no card");
        return;
    }
    if (isDir) {
        if (G->job.kind) jobStop("replaced by logdel");
        G->job.n = 0;
        jobOpen(JOB_DEL, path, nm.c_str());
        Serial.printf("OK logdel %s: deleting\n", nm.c_str());
        return;
    }
    shell_spi_lock();
    bool ok = unlink(path) == 0;
    shell_spi_unlock();
    if (ok) Serial.printf("OK logdel %s\n", nm.c_str());
    else Serial.printf("ERR logdel: no %s on the card\n", nm.c_str());
}

/* --------------------------------------------------------------- console */
static void fmtBytes(char *o, size_t n, uint64_t b)
{
    if (b < 1024) snprintf(o, n, "%u B", (unsigned)b);
    else if (b < 1024ull * 1024) snprintf(o, n, "%.1f KB", b / 1024.0);
    else if (b < 1024ull * 1024 * 1024) snprintf(o, n, "%.1f MB", b / 1048576.0);
    else snprintf(o, n, "%.1f GB", b / 1073741824.0);
}

static void totals(uint64_t *written, uint32_t *lines, uint32_t *waiting, int *open)
{
    *written = 0, *lines = 0, *waiting = 0, *open = 0;
    for (int i = 0; i < SLF_N; i++) {
        *written += G->c.f[i].written;
        *lines += G->c.f[i].lines;
        *waiting += sl_waiting(&G->c, i);
        *open += G->c.f[i].fd >= 0;
    }
}

static void printStatus(void)
{
    if (!G) {
        Serial.println("LOGST {\"on\":0,\"card\":\"no memory\"}");
        return;
    }
    char kinds[160];
    SlBuf k;
    sb_init(&k, kinds, sizeof kinds);
    for (int i = 0; i < LK_N; i++) sb_f(&k, "%s\"%s\":%d", i ? "," : "", k_kname[i], kindOn(i) ? 1 : 0);
    uint64_t written;
    uint32_t lines, waiting;
    int open;
    totals(&written, &lines, &waiting, &open);
    char sess[12] = "";
    if (G->started) snprintf(sess, sizeof sess, "log/%04u", G->session);
    Serial.printf("LOGST {\"on\":%d,\"card\":\"%s\",\"session\":\"%s\",\"clock\":%d,\"free_mb\":%lu,\"total_mb\":%lu,"
                  "\"kinds\":{%s},\"written\":%llu,\"lines\":%lu,\"waiting\":%lu,\"dropped\":%lu,\"open\":%d,\"max_ms\":%lu,"
                  "\"slow\":%lu,\"wigle_rows\":%lu,\"wigle_nofix\":%lu,\"wigle_noclock\":%lu,\"flights_up\":%d,"
                  "\"flights_done\":%lu,\"kml_waiting\":%d,\"kml_dropped\":%lu,\"error\":\"%s\"}\n",
                  G->on ? 1 : 0, G->ejecting ? "ejecting" : k_card[G->card], sess, utcMs() ? 1 : 0,
                  (unsigned long)(G->spaceKnown ? G->freeB >> 20 : 0), (unsigned long)(G->spaceKnown ? G->totalB >> 20 : 0),
                  kinds, (unsigned long long)written, (unsigned long)lines, (unsigned long)waiting,
                  (unsigned long)droppedAll(), open, (unsigned long)((G->maxOpUs + 999) / 1000),
                  (unsigned long)G->slowOps, (unsigned long)G->wigleRows, (unsigned long)G->wigleNoFix,
                  (unsigned long)G->wigleNoClock, sl_flights_up(&G->fl), (unsigned long)G->flightsDone,
                  sl_flights_ending(&G->fl), (unsigned long)G->kmlDropped, G->err);
}

static int kindOf(const String &s)
{
    for (int i = 0; i < LK_N; i++)
        if (s == k_kname[i]) return i;
    if (s == "wd") return LK_WD;
    if (s == "det" || s == "dets") return LK_DETS;
    if (s == "rid" || s == "drone") return LK_DRONES;
    if (s == "node" || s == "pos") return LK_NODES;
    if (s == "probe") return LK_PROBES;
    if (s == "sensor" || s == "grove") return LK_SENSORS;
    return -1;
}

static void logVerb(const String &rest)
{
    String a = rest, b;
    int sp = rest.indexOf(' ');
    if (sp > 0) a = rest.substring(0, sp), b = rest.substring(sp + 1);
    a.trim();
    b.trim();
    if (a == "" || a == "status") {
        printStatus();
        return;
    }
    if (a == "on" || a == "off") {
        bool on = a == "on";
        if (on != G->on) {
            if (!on) {
                event("logging", "off");
                G->closing = G->card == CARD_OK;   /* what waits is written, then the files close */
            }
            G->on = on;
            save();
            if (on) event("logging", "on");
        }
        Serial.printf("OK log %s\n", on ? "on" : "off");
        printStatus();
        return;
    }
    int k = kindOf(a);
    if (k >= 0) {
        if (b != "on" && b != "off") {
            Serial.println("ERR usage: log <kind> on|off");
            return;
        }
        bool on = b == "on";
        if (kindOn(k) != on) {
            G->mask = on ? (uint16_t)(G->mask | (1u << k)) : (uint16_t)(G->mask & ~(1u << k));
            save();
            event(k_kname[k], "%s", on ? "on" : "off");
        }
        Serial.printf("OK log %s %s\n", k_kname[k], on ? "on" : "off");
        printStatus();
        return;
    }
    if (a == "new") {
        if (!G->on || G->card != CARD_OK || !G->started) {
            Serial.println("ERR log new: no session is being written (log on, log mount)");
            return;
        }
        G->renew = true;
        Serial.printf("OK log new: log/%04u is written out, then the next session starts\n", G->session);
        return;
    }
    if (a == "mount") {
        if (cardBusy()) {
            Serial.println("ERR log mount: a capture or a download has the card (stop it first)");
            return;
        }
        map_sd_remount();
        bool ok = map_sd_ready();
        Serial.printf("OK log mount: %s\n", ok ? "card mounted" : map_sd_state());
        return;
    }
    if (a == "eject") {
        if (G->card != CARD_OK) {
            sl_close_all(&G->c);
            if (G->card != CARD_NONE && G->card != CARD_WAIT) G->card = CARD_EJECTED;
            Serial.println("OK log eject: nothing open, the card can come out");
            return;
        }
        G->ejecting = true;
        Serial.println("OK log eject: writing what waits (then: the card can come out)");
        return;
    }
    if (a == "sync") {
        uint64_t w;
        uint32_t l, waiting;
        int o;
        totals(&w, &l, &waiting, &o);
        G->flushAll = G->card == CARD_OK;
        Serial.printf("OK log sync: %lu bytes to write\n", (unsigned long)waiting);
        return;
    }
    Serial.println("ERR usage: log [on|off|<kind> on|off|new|mount|eject|sync] "
                   "(kinds: wigle wardrive drones detections nodes fpv probes sensors)");
}

bool sdlog_console(const String &verb, const String &rest)
{
    if (verb != "log" && verb != "logfiles" && verb != "logdel") return false;
    if (!begin()) {
        Serial.println("ERR log: no PSRAM for the card log");
        return true;
    }
    if (verb == "log") logVerb(rest);
    else if (verb == "logfiles") startList(rest);
    else startDel(rest);
    return true;
}

/* -------------------------------------------------------------- the loop */
void sdlog_tick(void)
{
    uint32_t now = millis();
    if (!G && !begin()) return;                 /* from the first pass: what is found waits for the card */
    if (map_sd_taken()) return;                 /* being formatted: what is found waits for it too */
    if (G->job.kind) jobStep();
    if (!G->on && !G->closing) return;
    cardCheck(now);                             /* the first pass mounts the card, behind the boot clip */
    if (now - G->houseMs >= 1000) {
        G->houseMs = now;
        house(now);
    }
    kmlService(now);
    if (G->card != CARD_OK) return;
    /* one piece of card work at most every GAP_MS (sooner while a queue fills, never
     * sooner after a slow one: then the loop and the phone's link go first) */
    if (ms_ahead(G->nextOp, now, 10000u) && (G->resting || !filling())) return;   /* (set REST_MS ahead at most) */
    bool all = G->flushAll || G->closing || G->ejecting || G->renew;
    /* The MAP moves: a piece (8 to 13 ms, 40 on a slow card) would stop it. What waits has its queue:
     * held until the map stands, HOLD_MS at most (a drive goes on for hours), unless one fills. */
    static uint32_t s_held;
    if (!shell_hurrying()) s_held = 0;
    else if (!all && !filling()) {
        if (!s_held) s_held = ms_stamp(now);
        if (now - s_held + 1 < HOLD_MS) return;
    }
    uint32_t t0 = micros();
    int r = sl_step(&G->c, now, all);
    uint32_t us = micros() - t0;
    if (r == SL_FAILED) {
        cardFailed(now);
        return;
    }
    if (r != SL_NOTHING) {
        G->ops++;
        if (us > G->maxOpUs) G->maxOpUs = us;
        G->resting = us > SLOW_US;
        if (G->resting) G->slowOps++;
        G->nextOp = now + (G->resting ? REST_MS : GAP_MS);
        return;
    }
    if (!all || !allOnCard()) return;
    sl_close_all(&G->c);                        /* everything is on the card */
    if (G->renew) {
        G->renew = false;
        newSession();
        printStatus();
    }
    if (G->closing) {
        G->closing = false;
        Serial.println("OK log off: written out, the files are closed");
    }
    if (G->ejecting) {
        G->ejecting = false;
        G->card = CARD_EJECTED;
        shell_toast("CARD SAFE TO REMOVE", C_ACCENT, 3000);
        Serial.println("OK log eject: the card can come out (log mount when it is back)");
    }
    if (G->flushAll) {
        G->flushAll = false;
        Serial.println("OK log sync: all on the card");
    }
}

bool sdlog_path(const char *name, char *out, size_t n)
{
    bool isDir;
    return sl_log_path(name, SD_ROOT, out, n, &isDir) && !isDir;
}

void sdlog_sync_open(void)
{
    if (!G || G->card != CARD_OK) return;
    for (int i = 0; i < SLF_N; i++) {
        SlFileSt &f = G->c.f[i];
        if (f.fd < 0 || !f.dirty) continue;
        if (io_fsync(f.fd) == 0) f.dirty = false;
    }
}

void sdlog_card_closing(void)
{
    if (!G) return;
    sl_close_all(&G->c);
    if (G->job.kind && G->job.d) jobStop("the card was mounted again");
}

const char *sdlog_kind_name(int k) { return k >= 0 && k < LK_N ? k_kname[k] : ""; }
const char *sdlog_kind_label(int k) { return k >= 0 && k < LK_N ? k_klabel[k] : ""; }
bool sdlog_on(void) { return G ? G->on : true; }
int sdlog_card(void) { return !G ? 0 : G->card == CARD_OK ? 2 : G->card == CARD_FULL ? 1 : 0; }
bool sdlog_kind_on(int k) { return G ? kindOn(k) : true; }

/* ------------------------------------------------------------- producers */
void sdlog_wd(const WdSight &s, const char *line, int len)
{
    bool wd = taking(LK_WD), wg = taking(LK_WIGLE) && (s.kind == 1 || s.kind == 2);
    if (!wd && !wg) return;
    uint32_t now = millis();
    if (wd && line && len > 0) {
        char t[64];
        SlBuf b;
        sb_init(&b, t, sizeof t);
        jsonTime(&b, now);
        sl_put_json(&G->c, SLF_WD, line, (size_t)len, t, now);
    }
    if (!wg) return;
    int64_t ms = utcMs();
    if (!s.hasPos) {                            /* WiGLE takes only placed sightings */
        G->wigleNoFix++;
        return;
    }
    if (!ms) {                                  /* ... and dated ones: the phone sets the clock */
        G->wigleNoClock++;
        return;
    }
    SlWigle w;
    w.ble = s.kind == 2;
    w.mac = s.mac;
    w.name = s.txt;
    w.sec = s.sec;
    w.wcap = s.wcap;
    w.ch = s.ch;
    w.rssi = s.rssi;
    w.lat = s.lat;
    w.lon = s.lon;
    w.acc = s.acc;
    w.alt = 0;
    w.unixS = ms / 1000;
    w.mfr = w.ble ? s.mfr : 0;
    int n = sl_wigle_row(G->row, sizeof G->row, w);
    if (n && sl_put(&G->c, SLF_WIGLE, G->row, (size_t)n, now)) G->wigleRows++;
}

void sdlog_wd_mesh(const char *line, int len)
{
    if (!taking(LK_WD) || !line || len <= 0) return;
    uint32_t now = millis();
    char t[64];
    SlBuf b;
    sb_init(&b, t, sizeof t);
    jsonTime(&b, now);
    sl_put_json(&G->c, SLF_WD, line, (size_t)len, t, now);
}

static int16_t rd16(const uint8_t *&p)
{
    int16_t v = (int16_t)(p[0] | (p[1] << 8));
    p += 2;
    return v;
}
static int32_t rd32(const uint8_t *&p)
{
    int32_t v = (int32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24));
    p += 4;
    return v;
}
static void textField(char *o, size_t n, const uint8_t *p, int max)
{
    size_t k = 0;
    for (int i = 0; i < max && p[i] && k + 1 < n; i++) o[k++] = (p[i] >= 0x20 && p[i] < 0x7f) ? (char)p[i] : '?';
    o[k] = 0;
}

/* rid.cpp's wire body (RID_BODY_LEN): id3 rssi src has mac6 lat lon altGeo altBaro height
 * speed vspeed dir status uaType idType opLoc plat plon palt id20 opId20 desc23 */
static void decodeRid(const uint8_t *b, SlDrone &d)
{
    memset(&d, 0, sizeof d);
    const uint8_t *p = b;
    snprintf(d.node, sizeof d.node, "%02X%02X%02X", p[0], p[1], p[2]);
    p += 3;
    d.rssi = (int8_t)*p++;
    d.src = *p++;
    d.has = *p++;
    snprintf(d.mac, sizeof d.mac, "%02x:%02x:%02x:%02x:%02x:%02x", p[0], p[1], p[2], p[3], p[4], p[5]);
    p += 6;
    d.lat = rd32(p) / 1e7;
    d.lon = rd32(p) / 1e7;
    d.alt = rd16(p);
    d.altBaro = rd16(p);
    d.hagl = rd16(p);
    d.spd = (uint16_t)rd16(p) / 100.0f;
    d.vspd = rd16(p) / 100.0f;
    d.hdg = (uint16_t)rd16(p) / 10.0f;
    d.status = *p++;
    d.uaType = *p++;
    d.idType = *p++;
    d.opLoc = *p++;
    d.plat = rd32(p) / 1e7;
    d.plon = rd32(p) / 1e7;
    d.palt = rd16(p);
    if (d.has & SL_H_BASIC) textField(d.id, sizeof d.id, p, 20);
    if (d.has & SL_H_OP) textField(d.op, sizeof d.op, p + 20, 20);
    if (d.has & SL_H_SELF) textField(d.desc, sizeof d.desc, p + 40, 23);
}

void sdlog_rid(const uint8_t *body)
{
    if (!taking(LK_DRONES)) return;
    uint32_t now = millis();
    SlDrone d;
    decodeRid(body, d);
    /* the same report twice within a second and a half (a mesh copy): once */
    uint32_t sum = fnv(body, RID_BODY_LEN);
    RidSeen *rs = nullptr, *old = &G->rids[0];
    for (int i = 0; i < RIDS_N && !rs; i++) {
        if (!strcmp(G->rids[i].mac, d.mac)) rs = &G->rids[i];
        else if ((int32_t)(G->rids[i].ms - old->ms) < 0) old = &G->rids[i];
    }
    if (rs && rs->sum == sum && now - rs->ms < 1500) return;
    if (!rs) {
        rs = old;
        strlcpy(rs->mac, d.mac, sizeof rs->mac);
    }
    rs->sum = sum;
    rs->ms = now;
    int64_t ms = utcMs();
    SlFlight *f = sl_flight_add(&G->fl, d, now, ms);   /* nullptr only with no PSRAM left */
    char faa[160];                              /* drone-mesh-mapper's faa_data: a JSON object */
    SlBuf fb;
    sb_init(&fb, faa, sizeof faa);
    const FaaRec *r = d.id[0] ? faa_get(d.id) : nullptr;
    if (r && r->state == FAA_FOUND) {
        sb_str(&fb, "{\"make\":\"");
        sb_json(&fb, r->make);
        sb_str(&fb, "\",\"model\":\"");
        sb_json(&fb, r->model);
        sb_str(&fb, "\",\"status\":\"");
        sb_json(&fb, r->status);
        sb_str(&fb, "\"}");
    } else {
        sb_str(&fb, r && r->state == FAA_MISSING ? "{\"status\":\"not listed\"}" : "{}");
    }
    int n = sl_drone_row(G->row, sizeof G->row, d, ms, now, f ? f->num : 0, dash_alias(d.mac), fb.over ? "{}" : faa, here());
    putRow(SLF_DRONES, G->row, n, now);
}

void sdlog_det(const char *node, const char *mac, const char *match, const char *desc, int rssi, uint8_t type, bool wifi,
               bool update)
{
    if (!taking(LK_DETS) || !node || !mac) return;
    uint32_t now = millis();
    char self[7];
    rbmesh_self_id(self);
    SlHere h = {};
    const char *pos = "";
    if (!strcmp(node, self)) {                  /* this Recon's own: where it is */
        GpsUse u;
        h = here(&u);
        pos = gpsUseName(u);
    } else if (const DashNode *dn = dash_node(node)) {   /* a node's: where it said it was lately */
        if (dn->hasPos && now - dn->posMs < 120000UL) {
            h.ok = true;
            h.lat = dn->lat;
            h.lon = dn->lon;
            h.acc = dn->acc;
            pos = "node";
        }
    }
    int n = sl_det_row(G->row, sizeof G->row, utcMs(), now, update, node, mac, dash_alias(mac), type, match, desc, rssi,
                       wifi, dash_muted(mac), h, pos);
    putRow(SLF_DETS, G->row, n, now);
}

/* Every position report: this Recon's own each second with a fix (its track), the mesh's
 * nodes as they send them (every 10 s, sooner when they move). */
void sdlog_pos(const char *id, double lat, double lon, float acc, uint8_t sats)
{
    if (!taking(LK_NODES) || !id || strlen(id) != 6) return;
    uint32_t now = millis();
    char self[7];
    rbmesh_self_id(self);
    bool me = !strcmp(id, self);
    const DashNode *dn = dash_node(id);
    int n = sl_node_row(G->row, sizeof G->row, utcMs(), now, id, dn ? dn->alias : "", me, lat, lon, acc, sats,
                        me ? gpsUseName(gpsUse()) : "mesh");
    putRow(SLF_NODES, G->row, n, now);
}

void sdlog_fpv(bool lock, const char *ch, unsigned mhz, unsigned level)
{
    if (!taking(LK_FPV)) return;
    uint32_t now = millis();
    putRow(SLF_FPV, G->row, sl_fpv_row(G->row, sizeof G->row, utcMs(), now, lock, ch, mhz, level, here()), now);
}

void sdlog_probe(const char *j, int len)
{
    if (!taking(LK_PROBES) || !j || len <= 0) return;
    uint32_t now = millis();
    int n = sl_probe_row(G->row, sizeof G->row, utcMs(), now, j, (size_t)len, here());
    if (n > 0) sl_put(&G->c, SLF_PROBES, G->row, (size_t)n, now);
}

/* Every reading the C5 sends (each chip every 2 s; an SGP30 every second), and what is
 * plugged in whenever that changes (the C5 says it again every 10 s). */
void sdlog_sensor(const char *j, int len)
{
    if (!taking(LK_SENSORS) || !j || len < 2) return;
    uint32_t now = millis();
    char port[12];
    bool isPort = sl_jstr(j, (size_t)len, "port", port, sizeof port);
    if (isPort) {
        uint32_t h = fnv(j, (size_t)len);
        if (h == G->portSum) return;
        G->portSum = h;
    }
    char t[200];
    SlBuf b;
    sb_init(&b, t, sizeof t);
    jsonTime(&b, now);
    if (!isPort) {                              /* a reading: where, and from which unit */
        SlHere h = here();
        if (h.ok) sb_f(&b, "\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,", h.lat, h.lon, (double)h.acc);
        const char *u = sensors_unit();
        if (u && *u && !memmem(j, (size_t)len, "\"unit\"", 6)) {
            sb_str(&b, "\"unit\":\"");
            sb_json(&b, u);
            sb_str(&b, "\",");
        }
    }
    if (!b.over) sl_put_json(&G->c, SLF_SENSORS, j, (size_t)len, t, now);
}

/* ------------------------------------------------------- SETTINGS > LOGS */
void sdlog_ui_state(char *o, size_t n)
{
    const char *s;
    if (!G) s = s_noMem ? "NO MEMORY" : "STARTING";
    else if (G->ejecting) s = "EJECTING";
    else if (G->card == CARD_EJECTED) s = "SAFE TO REMOVE";
    else if (!G->on) s = G->closing ? "CLOSING" : "OFF";
    else if (G->renew) s = "NEW SESSION";
    else {
        static const char *const k[] = { "STARTING", "NO CARD", "ON", "CARD FULL", "CARD LOST", "SAFE TO REMOVE" };
        s = k[G->card];
    }
    snprintf(o, n, "%s", s);
}

void sdlog_ui_kinds(char *o, size_t n)
{
    int on = 0;
    for (int k = 0; k < LK_N; k++) on += sdlog_kind_on(k);
    snprintf(o, n, "%d OF %d", on, LK_N);
}

void sdlog_ui_kind(int k, char *o, size_t n)
{
    if (!sdlog_kind_on(k)) {
        snprintf(o, n, "OFF");
        return;
    }
    double la, lo;
    float acc;
    if ((k == LK_WIGLE || k == LK_WD) && !wdOn()) snprintf(o, n, "ON (WD OFF)");
    else if (k == LK_WIGLE && !utcMs()) snprintf(o, n, "ON (NO CLOCK)");
    else if (k == LK_WIGLE && !gpsFix(la, lo, acc)) snprintf(o, n, "ON (NO FIX)");
    else snprintf(o, n, "ON");
}

void sdlog_ui_session(char *o, size_t n)
{
    if (!G || !G->started) {
        snprintf(o, n, "-");
        return;
    }
    uint64_t w;
    uint32_t l, waiting;
    int op;
    totals(&w, &l, &waiting, &op);
    char sz[16];
    fmtBytes(sz, sizeof sz, w);
    snprintf(o, n, "%04u  %s", G->session, sz);
}

void sdlog_ui_space(char *o, size_t n)
{
    if (!G || !G->spaceKnown) {
        snprintf(o, n, "%s", map_sd_state());
        return;
    }
    char sz[16];
    fmtBytes(sz, sizeof sz, G->freeB);
    snprintf(o, n, "%s FREE", sz);
}

void sdlog_ui_written(char *o, size_t n)
{
    if (!G) {
        snprintf(o, n, "-");
        return;
    }
    uint64_t w;
    uint32_t l, waiting;
    int op;
    totals(&w, &l, &waiting, &op);
    char sz[16];
    fmtBytes(sz, sizeof sz, w);
    snprintf(o, n, "%s  %lu LINES", sz, (unsigned long)l);
}

void sdlog_ui_waiting(char *o, size_t n)
{
    if (!G) {
        snprintf(o, n, "-");
        return;
    }
    uint64_t w;
    uint32_t l, waiting;
    int op;
    totals(&w, &l, &waiting, &op);
    fmtBytes(o, n, waiting);
}

void sdlog_ui_dropped(char *o, size_t n)
{
    uint32_t d = G ? droppedAll() : 0;
    if (!d) snprintf(o, n, "NONE");
    else snprintf(o, n, "%lu LINES", (unsigned long)d);
}

int sdlog_ui_file(int i)
{
    if (!G || !G->started) return -1;
    for (int k = 0; k < SLF_N; k++) {
        const SlFileSt &f = G->c.f[k];
        if ((f.written || f.size || f.part > 1) && !i--) return k;
    }
    return -1;
}

const char *sdlog_ui_file_label(int f)
{
    static const char *const k[SLF_N] = { "WIGLE.CSV", "WARDRIVE.JSONL", "DRONES.CSV", "FLIGHTS.CSV", "FLIGHTS.KML",
                                          "DETECTIONS.CSV", "NODES.CSV", "FPV.CSV", "PROBES.CSV", "SENSORS.JSONL",
                                          "EVENTS.CSV" };
    return f >= 0 && f < SLF_N ? k[f] : "";
}

void sdlog_ui_file_value(int f, char *o, size_t n)
{
    if (!G || f < 0 || f >= SLF_N) {
        snprintf(o, n, "-");
        return;
    }
    const SlFileSt &s = G->c.f[f];
    char sz[16];
    fmtBytes(sz, sizeof sz, s.written);
    if (s.part > 1) snprintf(o, n, "%s P%u", sz, s.part);
    else snprintf(o, n, "%s", sz);
}
