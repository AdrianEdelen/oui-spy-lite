/*
 * sd_log_core.cpp - the card log's logic. See sd_log_core.h.
 */
#include "sd_log_core.h"
#include "rid_serial.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void cpy(char *o, const char *s, size_t n)
{
    if (!n) return;
    size_t k = 0;
    for (; s && s[k] && k + 1 < n; k++) o[k] = s[k];
    o[k] = 0;
}

/* ------------------------------------------------------------ the files */
static const char *const k_base[SLF_N] = { "wigle", "wardrive", "drones", "flights", "flights", "detections",
                                           "nodes", "fpv", "probes", "sensors", "events" };
static const char *const k_ext[SLF_N] = { "csv", "jsonl", "csv", "csv", "kml", "csv", "csv", "csv", "csv", "jsonl", "csv" };

/* drones.csv starts with drone-mesh-mapper's own columns, in its order, so its tools read it. */
static const char *const k_head[SLF_N] = {
    "",
    "",
    "timestamp,alias,mac,rssi,drone_lat,drone_long,drone_altitude,pilot_lat,pilot_long,basic_id,faa_data,"
    "flight,up_ms,node,src,id_type,ua_type,height_agl,alt_baro,speed,vspeed,heading,status,pilot_alt,operator_id,"
    "self_id,recon_lat,recon_lon\n",
    "flight,start,end,duration_s,basic_id,mac,alias,ua_type,operator_id,self_id,reports,start_lat,start_lon,end_lat,"
    "end_lon,max_alt_m,max_height_m,max_speed_ms,distance_m,pilot_lat,pilot_lon,max_from_pilot_m,rssi_min,rssi_max,"
    "nodes,other_macs,faa_make,faa_model,faa_status,start_up_ms,end_up_ms\n",
    "",
    "utc,up_ms,event,node,mac,alias,type,match,desc,rssi,band,muted,lat,lon,acc,pos\n",
    "utc,up_ms,node,alias,self,lat,lon,acc,sats,src\n",
    "utc,up_ms,event,ch,mhz,level,lat,lon,acc\n",
    "utc,up_ms,mac,ssid,rssi,ch,band,lat,lon,acc\n",
    "",
    "utc,up_ms,event,detail\n",
};

const char *sl_file_base(int f) { return f >= 0 && f < SLF_N ? k_base[f] : ""; }
const char *sl_file_ext(int f) { return f >= 0 && f < SLF_N ? k_ext[f] : ""; }
const char *sl_file_header(int f) { return f >= 0 && f < SLF_N ? k_head[f] : ""; }

void sl_file_path(char *out, size_t n, const char *dir, int f, int part)
{
    if (part > 1) snprintf(out, n, "%s/%s-%d.%s", dir, sl_file_base(f), part, sl_file_ext(f));
    else snprintf(out, n, "%s/%s.%s", dir, sl_file_base(f), sl_file_ext(f));
}

/* --------------------------------------------------------------- rings */
static uint32_t rUsed(const SlRing &r) { return r.head >= r.tail ? r.head - r.tail : r.cap - r.tail + r.head; }
static uint32_t rFree(const SlRing &r) { return r.cap ? r.cap - 1 - rUsed(r) : 0; }

static void rCopy(SlRing &r, uint32_t at, const char *s, uint32_t n)
{
    uint32_t k = n < r.cap - at ? n : r.cap - at;
    memcpy(r.b + at, s, k);
    if (n > k) memcpy(r.b, s + k, n - k);
}

void sl_init(SlCore *c, const SlIo *io)
{
    c->io = io;
    c->dir[0] = 0;
    for (int i = 0; i < SLF_N; i++) {
        SlFileSt &f = c->f[i];
        f.q.head = f.q.tail = 0;
        f.fd = -1;
        f.part = 1;
        f.footer = f.dirty = f.midLine = f.hold = f.fresh = f.cut = false;
        f.recWritten = 0;
        f.size = f.pendMs = f.usedMs = f.syncMs = 0;
        f.lines = f.dropped = 0;
        f.written = 0;
        c->head[i] = k_head[i];
        c->foot[i] = nullptr;
    }
    c->state = SL_ST_IDLE;
    c->err = 0;
    c->rotate = SL_ROTATE;
    c->rotations = 0;
    c->txFile = -1;
}

/* Every directory of c->dir past its first part (the card's mount point). */
static void mkdirs(SlCore *c)
{
    char p[sizeof c->dir];
    cpy(p, c->dir, sizeof p);
    const char *first = strchr(p + 1, '/');
    for (char *s = first ? (char *)first + 1 : nullptr; s && *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        c->io->mkdir(p, 0775);
        *s = '/';
    }
    c->io->mkdir(p, 0775);
}

void sl_session(SlCore *c, const char *dir)
{
    cpy(c->dir, dir, sizeof c->dir);
    for (int i = 0; i < SLF_N; i++) {
        SlFileSt &f = c->f[i];
        f.fd = -1;
        f.part = 1;
        f.size = 0;
        f.written = 0;
        f.recWritten = 0;
        f.footer = f.dirty = f.midLine = f.fresh = f.cut = false;
    }
    c->state = SL_ST_OK;
    c->err = 0;
    mkdirs(c);
}

void sl_resume(SlCore *c)
{
    sl_forget_all(c);
    c->state = SL_ST_OK;
    c->err = 0;
}

/* ------------------------------------------------------------- putting */
bool sl_begin(SlCore *c, int f, size_t most)
{
    c->txFile = -1;
    if (f < 0 || f >= SLF_N || !c->f[f].q.b) return false;
    SlFileSt &s = c->f[f];
    uint32_t room = rFree(s.q);
    if (room < most) {
        s.dropped++;
        return false;
    }
    c->txFile = (int8_t)f;
    c->txHead = s.q.head;
    c->txRoom = room;
    c->txOver = false;
    return true;
}

void sl_add(SlCore *c, const char *s, size_t n)
{
    if (c->txFile < 0 || c->txOver || !n) return;
    SlRing &r = c->f[c->txFile].q;
    if (n > c->txRoom) {
        c->txOver = true;
        return;
    }
    rCopy(r, c->txHead, s, (uint32_t)n);
    c->txHead = (c->txHead + (uint32_t)n) % r.cap;
    c->txRoom -= (uint32_t)n;
}

void sl_adds(SlCore *c, const char *s) { sl_add(c, s, strlen(s)); }

void sl_addf(SlCore *c, const char *fmt, ...)
{
    char b[256];
    va_list a;
    va_start(a, fmt);
    int k = vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (k < 0 || k >= (int)sizeof b) {
        c->txOver = true;
        return;
    }
    sl_add(c, b, (size_t)k);
}

bool sl_commit(SlCore *c, uint32_t now)
{
    int f = c->txFile;
    c->txFile = -1;
    if (f < 0) return false;
    SlFileSt &s = c->f[f];
    if (c->txOver) {
        s.dropped++;
        return false;
    }
    if (c->txHead == s.q.head) return true;
    if (!rUsed(s.q)) s.pendMs = now;
    s.q.head = c->txHead;
    s.lines++;
    return true;
}

void sl_discard(SlCore *c, int f)
{
    if (f < 0 || f >= SLF_N) return;
    c->f[f].q.tail = c->f[f].q.head;
}

bool sl_put(SlCore *c, int f, const char *s, size_t n, uint32_t now)
{
    if (!sl_begin(c, f, n)) return false;
    sl_add(c, s, n);
    return sl_commit(c, now);
}

uint32_t sl_waiting(const SlCore *c, int f) { return f >= 0 && f < SLF_N ? rUsed(c->f[f].q) : 0; }
uint32_t sl_free(const SlCore *c, int f) { return f >= 0 && f < SLF_N ? rFree(c->f[f].q) : 0; }

bool sl_settled(const SlCore *c)
{
    for (int i = 0; i < SLF_N; i++)
        if (rUsed(c->f[i].q) || (c->f[i].fd >= 0 && c->f[i].dirty)) return false;
    return true;
}

/* ------------------------------------------------------------- writing */
static int failWith(SlCore *c, int err)
{
    c->err = err ? err : EIO;
    c->state = c->err == ENOSPC ? SL_ST_FULL : SL_ST_ERROR;
    for (int i = 0; i < SLF_N; i++) {
        SlFileSt &f = c->f[i];
        if (c->foot[i] && f.recWritten) {       /* the card holds part of a folder: it starts again, in the next part */
            f.q.tail = f.q.head;
            f.recWritten = 0;
            f.fresh = f.cut = true;
        }
        if (f.midLine && !c->foot[i]) {         /* a line cut short: the rest of it goes too */
            while (rUsed(f.q)) {
                uint8_t ch = f.q.b[f.q.tail];
                f.q.tail = (f.q.tail + 1) % f.q.cap;
                if (ch == '\n') break;
            }
            f.midLine = false;
        }
        if (f.fd < 0) continue;
        c->io->close(f.fd);                     /* the handle goes even when the card does not answer */
        f.fd = -1;
        f.dirty = false;
    }
    return SL_FAILED;
}

static void closeOne(SlCore *c, int k)
{
    SlFileSt &f = c->f[k];
    if (f.fd < 0) return;
    c->io->close(f.fd);                         /* close syncs */
    f.fd = -1;
    f.dirty = false;
}

void sl_close_all(SlCore *c)
{
    for (int i = 0; i < SLF_N; i++) closeOne(c, i);
}

void sl_forget_all(SlCore *c)
{
    for (int i = 0; i < SLF_N; i++) {
        c->f[i].fd = -1;
        c->f[i].dirty = false;
    }
}

static bool writeAll(SlCore *c, int fd, const char *s, size_t n)
{
    while (n) {
        ssize_t w = c->io->write(fd, s, n);
        if (w <= 0) {
            if (!w) errno = ENOSPC;
            return false;
        }
        s += w;
        n -= (size_t)w;
    }
    return true;
}

/* The file open, at its end: a new one gets its header (and footer); one that is there
 * already goes on (a KML when it ends with its footer, or in the middle of the folder this
 * Recon was writing, exactly as it left it; a line file on a line of its own); one too big
 * or damaged makes way for the next part. */
static bool openFile(SlCore *c, int k, uint32_t now)
{
    SlFileSt &f = c->f[k];
    const char *foot = c->foot[k];
    size_t fl = foot ? strlen(foot) : 0;
    if (f.fd >= 0 && !fl && !f.midLine && f.size >= c->rotate) {
        closeOne(c, k);
        f.part++;
        c->rotations++;
    }
    if (f.fd >= 0) return true;
    if (fl && f.fresh) {                        /* the last part's end is unknown: the next part */
        f.fresh = false;
        f.part++;
        c->rotations++;
    }
    uint32_t was = f.size;
    for (int tries = 0; tries < 4; tries++) {
        int open = 0, lru = -1;
        for (int i = 0; i < SLF_N; i++) {
            if (c->f[i].fd < 0) continue;
            open++;
            if (lru < 0 || (int32_t)(c->f[i].usedMs - c->f[lru].usedMs) < 0) lru = i;
        }
        if (open >= SL_OPEN_MAX && lru >= 0) closeOne(c, lru);
        char path[sizeof c->dir + 32];
        sl_file_path(path, sizeof path, c->dir, k, f.part);
        int fd = c->io->open(path, O_RDWR | O_CREAT, 0666);
        if (fd < 0 && errno == ENOENT) {        /* another card, or its directory went */
            mkdirs(c);
            fd = c->io->open(path, O_RDWR | O_CREAT, 0666);
        }
        if (fd < 0 && (errno == EMFILE || errno == ENFILE)) {
            sl_close_all(c);                    /* the card's handles are shared: give ours back */
            fd = c->io->open(path, O_RDWR | O_CREAT, 0666);
        }
        if (fd < 0) {
            failWith(c, errno);
            return false;
        }
        off_t end = c->io->lseek(fd, 0, SEEK_END);
        if (end < 0) {
            int e = errno;
            c->io->close(fd);
            failWith(c, e);
            return false;
        }
        f.fd = fd;
        f.size = (uint32_t)end;
        f.footer = f.midLine = false;
        f.dirty = false;
        f.usedMs = f.syncMs = now;
        /* a folder of ours half on the card goes on only in the file it started in, as it was left */
        bool ours = fl && f.recWritten && (uint32_t)end == was;
        if (fl && f.recWritten && !ours) {
            f.q.tail = f.q.head;                 /* its start is not here: it is put again (sl_kml_step) */
            f.recWritten = 0;
            f.cut = true;
        }
        if (ours) return true;
        if (!end) {
            const char *head = c->head[k] ? c->head[k] : "";
            size_t hl = strlen(head);
            if ((hl && !writeAll(c, fd, head, hl)) || (fl && !writeAll(c, fd, foot, fl))) {
                failWith(c, errno);
                return false;
            }
            f.size = (uint32_t)(hl + fl);
            f.footer = fl > 0;
            f.dirty = f.size > 0;
            return true;
        }
        if (fl) {
            char t[48];
            bool ok = (size_t)end >= fl && fl < sizeof t && c->io->lseek(fd, end - (off_t)fl, SEEK_SET) >= 0 &&
                      c->io->read(fd, t, fl) == (ssize_t)fl && !memcmp(t, foot, fl);
            if (ok) {
                f.footer = true;
                return true;
            }
        } else if ((uint32_t)end < c->rotate) {
            char last = '\n';
            if (c->io->lseek(fd, end - 1, SEEK_SET) >= 0 && c->io->read(fd, &last, 1) == 1 && last != '\n') {
                if (c->io->lseek(fd, 0, SEEK_END) < 0 || !writeAll(c, fd, "\n", 1)) {
                    failWith(c, errno);
                    return false;
                }
                f.size++;
                f.dirty = true;
            }
            c->io->lseek(fd, 0, SEEK_END);
            return true;
        }
        closeOne(c, k);                          /* a part damaged or full: the next one */
        f.part++;
        c->rotations++;
    }
    failWith(c, EIO);
    return false;
}

static int writeOne(SlCore *c, int k, uint32_t now)
{
    SlFileSt &f = c->f[k];
    if (!openFile(c, k, now)) return SL_FAILED;
    if (!rUsed(f.q)) return SL_WROTE;            /* a cut folder's rest went: the open was the work */
    const char *foot = c->foot[k];
    size_t fl = foot ? strlen(foot) : 0;
    if (f.footer && fl) {                        /* what comes next goes where the footer was */
        if (c->io->lseek(f.fd, (off_t)(f.size - fl), SEEK_SET) < 0) return failWith(c, errno);
        f.size -= (uint32_t)fl;
        f.footer = false;
    }
    uint32_t used = rUsed(f.q);
    uint32_t n = f.q.head >= f.q.tail ? f.q.head - f.q.tail : f.q.cap - f.q.tail;
    if (n > SL_CHUNK) n = SL_CHUNK;
    const uint8_t *p = f.q.b + f.q.tail;
    if (n < used) {                              /* stop at a line's end when there is one */
        uint32_t e = n;
        while (e && p[e - 1] != '\n') e--;
        if (e) n = e;
    }
    ssize_t w = c->io->write(f.fd, p, n);
    if (w < 0) return failWith(c, errno);
    if (!w) return failWith(c, ENOSPC);
    f.q.tail = (f.q.tail + (uint32_t)w) % f.q.cap;
    f.size += (uint32_t)w;
    f.written += (uint32_t)w;
    f.dirty = true;
    f.usedMs = now;
    f.midLine = p[w - 1] != '\n';
    if (fl) f.recWritten += (uint32_t)w;
    if (fl && !rUsed(f.q) && !f.hold) {
        if (!writeAll(c, f.fd, foot, fl)) return failWith(c, errno);
        f.size += (uint32_t)fl;
        f.footer = true;
        f.recWritten = 0;
    }
    return SL_WROTE;
}

int sl_step(SlCore *c, uint32_t now, bool all)
{
    if (c->state != SL_ST_OK) return SL_NOTHING;
    /* the file whose oldest line has waited longest, of those due */
    int pick = -1;
    for (int k = 0; k < SLF_N; k++) {
        const SlFileSt &f = c->f[k];
        uint32_t used = rUsed(f.q);
        if (!used) continue;
        bool due = all || used >= SL_WRITE_MIN || now - f.pendMs >= SL_HOLD_MS || used >= f.q.cap / 4 * 3;
        if (due && (pick < 0 || (int32_t)(f.pendMs - c->f[pick].pendMs) < 0)) pick = k;
    }
    if (pick >= 0) return writeOne(c, pick, now);
    /* nothing to write: make one file safe, or close one left alone */
    for (int k = 0; k < SLF_N; k++) {
        SlFileSt &f = c->f[k];
        if (f.fd < 0 || !f.dirty || (!all && now - f.syncMs < SL_SYNC_MS)) continue;
        if (c->io->fsync(f.fd) < 0) return failWith(c, errno);
        f.dirty = false;
        f.syncMs = now;
        return SL_SYNCED;
    }
    for (int k = 0; k < SLF_N; k++) {
        SlFileSt &f = c->f[k];
        if (f.fd < 0 || f.dirty || now - f.usedMs < SL_IDLE_MS) continue;
        closeOne(c, k);
        return SL_SYNCED;
    }
    return SL_NOTHING;
}

/* ---------------------------------------------------------- formatting */
void sb_init(SlBuf *b, char *p, size_t cap)
{
    b->p = p;
    b->cap = cap;
    b->n = 0;
    b->over = !cap;
    if (cap) p[0] = 0;
}

void sb_raw(SlBuf *b, const char *s, size_t n)
{
    if (b->over) return;
    if (b->n + n + 1 > b->cap) {
        b->over = true;
        return;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

void sb_str(SlBuf *b, const char *s) { sb_raw(b, s ? s : "", s ? strlen(s) : 0); }

void sb_f(SlBuf *b, const char *fmt, ...)
{
    if (b->over) return;
    va_list a;
    va_start(a, fmt);
    int k = vsnprintf(b->p + b->n, b->cap - b->n, fmt, a);
    va_end(a);
    if (k < 0 || b->n + (size_t)k + 1 > b->cap) {
        b->over = true;
        b->p[b->n] = 0;
        return;
    }
    b->n += (size_t)k;
}

/* The length of the well-formed UTF-8 sequence at s (1 to 4 bytes; 1 for any ASCII byte), or
 * 0 when the byte there starts none (a stray continuation, an overlong form, a surrogate, past
 * U+10FFFF, or cut short). */
static int utf8Len(const unsigned char *s)
{
    unsigned char c = s[0], lo = 0x80, hi = 0xBF;
    int n;
    if (c < 0x80) return 1;
    if (c >= 0xC2 && c <= 0xDF) {
        n = 2;
    } else if (c >= 0xE0 && c <= 0xEF) {
        n = 3;
        if (c == 0xE0) lo = 0xA0;
        else if (c == 0xED) hi = 0x9F;
    } else if (c >= 0xF0 && c <= 0xF4) {
        n = 4;
        if (c == 0xF0) lo = 0x90;
        else if (c == 0xF4) hi = 0x8F;
    } else {
        return 0;
    }
    if (s[1] < lo || s[1] > hi) return 0;
    for (int i = 2; i < n; i++)
        if (s[i] < 0x80 || s[i] > 0xBF) return 0;
    return n;
}

void sb_csv(SlBuf *b, const char *s)
{
    if (!s) s = "";
    const unsigned char *u = (const unsigned char *)s;
    /* quoted as WiGLE's app quotes a field (Apache Commons CSV, minimal): when what is written
     * starts with a space, '!', '"' or '#', ends with a space, or holds a comma or a quote */
    unsigned char first = 0, last = 0;
    bool q = false;
    for (size_t i = 0; u[i];) {
        int n = utf8Len(u + i);
        unsigned char c = n == 1 ? ((u[i] < 0x20 || u[i] == 0x7f) ? '?' : u[i]) : (n ? 0x80 : '?');
        if (!i) first = c;
        last = c;
        if (c == ',' || c == '"') q = true;
        i += n ? n : 1;
    }
    if (first && (first <= '#' || last <= ' ')) q = true;
    if (q) sb_raw(b, "\"", 1);
    for (size_t i = 0; u[i];) {
        int n = utf8Len(u + i);
        if (n == 1) {
            unsigned char c = u[i];
            if (c == '"') sb_raw(b, "\"\"", 2);
            else if (c < 0x20 || c == 0x7f) sb_raw(b, "?", 1);   /* control bytes: one line a row */
            else sb_raw(b, s + i, 1);
            i++;
        } else if (n) {
            sb_raw(b, s + i, (size_t)n);
            i += n;
        } else {
            sb_raw(b, "?", 1);                                  /* the file says UTF-8: no stray bytes */
            i++;
        }
    }
    if (q) sb_raw(b, "\"", 1);
}

void sb_json(SlBuf *b, const char *s)
{
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            char e[2] = { '\\', (char)c };
            sb_raw(b, e, 2);
        } else if (c < 0x20) {
            sb_f(b, "\\u%04x", c);
        } else {
            sb_raw(b, s, 1);
        }
    }
}

void sb_xml(SlBuf *b, const char *s)
{
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '&') sb_str(b, "&amp;");
        else if (c == '<') sb_str(b, "&lt;");
        else if (c == '>') sb_str(b, "&gt;");
        else if (c == '"') sb_str(b, "&quot;");
        else if (c == '\'') sb_str(b, "&apos;");
        else if (c < 0x20 || c >= 0x7f) sb_raw(b, "?", 1);   /* the file says UTF-8: no stray bytes */
        else sb_raw(b, s, 1);
    }
}

void sl_civil(int64_t t, int *y, int *mo, int *d, int *h, int *mi, int *s)
{
    int64_t days = t / 86400, rem = t % 86400;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    *h = (int)(rem / 3600);
    *mi = (int)(rem / 60 % 60);
    *s = (int)(rem % 60);
    /* days since 1970-01-01 to a date (Howard Hinnant's civil_from_days) */
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned mm = mp < 10 ? mp + 3 : mp - 9;
    *y = (int)((int64_t)yoe + era * 400 + (mm <= 2));
    *mo = (int)mm;
    *d = (int)dd;
}

void sb_iso(SlBuf *b, int64_t ms)
{
    if (ms <= 0) return;
    int y, mo, d, h, mi, s;
    sl_civil(ms / 1000, &y, &mo, &d, &h, &mi, &s);
    sb_f(b, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", y, mo, d, h, mi, s, (int)(ms % 1000));
}

void sb_wigle_time(SlBuf *b, int64_t t)
{
    int y, mo, d, h, mi, s;
    sl_civil(t, &y, &mo, &d, &h, &mi, &s);
    sb_f(b, "%04d-%02d-%02d %02d:%02d:%02d", y, mo, d, h, mi, s);
}

void sb_coord(SlBuf *b, double v) { sb_f(b, "%.7f", v); }

double sl_dist_m(double la1, double lo1, double la2, double lo2)
{
    const double R = 6371000.0, k = M_PI / 180.0;
    double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
    double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
    return 2 * R * atan2(sqrt(a), sqrt(1 - a));
}

/* -------------------------------------------------------------- WiGLE */
void sl_wigle_head(char *out, size_t n, const char *release)
{
    char r[32];
    size_t k = 0;
    for (const char *s = release ? release : ""; *s && k + 1 < sizeof r; s++)
        r[k++] = (*s == ',' || *s == ' ' || *s == '"' || (unsigned char)*s < 0x20) ? '_' : *s;
    r[k] = 0;
    snprintf(out, n,
             "WigleWifi-1.6,appRelease=%s,model=OUI-SPY Recon,release=%s,device=OUI-SPY Recon,display=320x172,"
             "board=XIAO ESP32-S3,brand=OUI-SPY,star=Sol,body=3,subBody=0\n"
             "MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,"
             "AccuracyMeters,RCOIs,MfgrId,Type\n",
             r, r);
}

void sl_wigle_auth(char *out, size_t n, bool ble, uint8_t sec, uint8_t wcap)
{
    if (ble) {
        cpy(out, "Misc [LE]", n);
        return;
    }
    /* Android's capability tags, as WiGLE's app writes them (and the phone app's export) */
    static const char *const k[] = { "", "[WEP]", "[WPA-PSK-CCMP]", "[WPA2-PSK-CCMP]", "[WPA3-SAE-CCMP]",
                                     "[WPA2-PSK-CCMP][WPA3-SAE-CCMP]" };
    if (sec >= sizeof k / sizeof k[0]) {        /* not known (a survey line): WiGLE shows it unknown */
        cpy(out, "", n);
        return;
    }
    snprintf(out, n, "%s%s[ESS]", k[sec], (wcap & 8) ? "[WPS]" : "");
}

int sl_wifi_mhz(unsigned ch)
{
    if (ch >= 1 && ch <= 13) return 2407 + 5 * (int)ch;
    if (ch == 14) return 2484;
    if (ch >= 32 && ch <= 177) return 5000 + 5 * (int)ch;
    if (ch >= 182 && ch <= 196) return 4000 + 5 * (int)ch;   /* 4.9 GHz (Japan) */
    return 0;
}

int sl_wigle_row(char *out, size_t cap, const SlWigle &w)
{
    SlBuf b;
    sb_init(&b, out, cap);
    const uint8_t *m = w.mac;
    sb_f(&b, "%02x:%02x:%02x:%02x:%02x:%02x,", m[0], m[1], m[2], m[3], m[4], m[5]);
    sb_csv(&b, w.name);
    char auth[64];
    sl_wigle_auth(auth, sizeof auth, w.ble, w.sec, w.wcap);
    sb_raw(&b, ",", 1);
    sb_csv(&b, auth);
    sb_raw(&b, ",", 1);
    sb_wigle_time(&b, w.unixS);
    /* Channel, Frequency: BLE on channel 0, no frequency (WiGLE's is a Bluetooth class there);
     * Wi-Fi its channel and its centre frequency, blank when not known */
    int mhz = w.ble ? 0 : sl_wifi_mhz(w.ch);
    if (w.ble) sb_raw(&b, ",0,", 3);
    else if (w.ch) sb_f(&b, ",%u,", (unsigned)w.ch);
    else sb_raw(&b, ",,", 2);
    if (mhz) sb_f(&b, "%d", mhz);
    sb_f(&b, ",%d,", (int)w.rssi);
    sb_coord(&b, w.lat);
    sb_raw(&b, ",", 1);
    sb_coord(&b, w.lon);
    /* AltitudeMeters, AccuracyMeters, RCOIs (none), MfgrId (BLE's company ID; blank for none, as
     * WiGLE's app leaves 0), Type */
    sb_f(&b, ",%.0f,%.1f,,", (double)w.alt, (double)w.acc);
    if (w.ble && w.mfr) sb_f(&b, "%u", (unsigned)w.mfr);
    sb_f(&b, ",%s\n", w.ble ? "BLE" : "WIFI");
    return b.over ? 0 : (int)b.n;
}

/* ------------------------------------------------------------- JSON in */
static size_t skipStr(const char *j, size_t len, size_t i)   /* i at the opening quote: past the closing one */
{
    for (i++; i < len && j[i] != '"'; i++)
        if (j[i] == '\\') i++;
    return i + 1;
}

/* The value of key in a flat object: [*vs, *ve), a string without its quotes. */
static bool jval(const char *j, size_t len, const char *key, size_t *vs, size_t *ve, bool *str)
{
    size_t i = 0, kl = strlen(key);
    while (i < len && j[i] != '{') i++;
    i++;
    while (i < len) {
        while (i < len && (j[i] == ' ' || j[i] == ',' || j[i] == '\t' || j[i] == '\n' || j[i] == '\r')) i++;
        if (i >= len || j[i] != '"') return false;
        size_t ks = i + 1;
        i = skipStr(j, len, i);
        if (i > len) return false;
        size_t ke = i - 1;
        while (i < len && j[i] == ' ') i++;
        if (i >= len || j[i] != ':') return false;
        i++;
        while (i < len && j[i] == ' ') i++;
        if (i >= len) return false;
        size_t s = i, e;
        bool isStr = j[i] == '"';
        if (isStr) {
            i = skipStr(j, len, i);
            if (i > len) return false;
            s++;
            e = i - 1;
        } else {
            int depth = 0;
            while (i < len) {
                char ch = j[i];
                if (ch == '"') {
                    i = skipStr(j, len, i);
                    continue;
                }
                if (ch == '{' || ch == '[') depth++;
                else if (ch == '}' || ch == ']') {
                    if (!depth) break;
                    depth--;
                } else if (ch == ',' && !depth) break;
                i++;
            }
            e = i;
        }
        if (ke - ks == kl && !memcmp(j + ks, key, kl)) {
            *vs = s;
            *ve = e;
            *str = isStr;
            return true;
        }
    }
    return false;
}

bool sl_jstr(const char *j, size_t len, const char *key, char *out, size_t n)
{
    size_t s, e;
    bool str;
    if (!n || !jval(j, len, key, &s, &e, &str) || !str) return false;
    size_t k = 0;
    for (size_t i = s; i < e && k + 1 < n; i++) {
        char ch = j[i];
        if (ch == '\\' && i + 1 < e) {
            char x = j[++i];
            ch = x == 'n' ? '\n' : x == 't' ? '\t' : x == 'r' ? '\r' : x == 'b' ? '\b' : x == 'f' ? '\f' : x;
            if (x == 'u') {
                i += 4;
                ch = '?';
            }
        }
        out[k++] = ch;
    }
    out[k] = 0;
    return true;
}

bool sl_jnum(const char *j, size_t len, const char *key, double *v)
{
    size_t s, e;
    bool str;
    if (!jval(j, len, key, &s, &e, &str) || str || e <= s || e - s > 30) return false;
    char b[32];
    memcpy(b, j + s, e - s);
    b[e - s] = 0;
    char *end;
    double d = strtod(b, &end);
    if (end == b) return false;
    *v = d;
    return true;
}

/* --------------------------------------------------------------- names */
int sl_session_num(const char *name)
{
    if (!name || strlen(name) != 4) return 0;
    for (int i = 0; i < 4; i++)
        if (name[i] < '0' || name[i] > '9') return 0;
    return atoi(name);
}

bool sl_log_path(const char *name, const char *root, char *out, size_t n, bool *isDir)
{
    if (!name || strncmp(name, "log/", 4)) return false;
    const char *p = name + 4;
    if (strnlen(p, 4) < 4) return false;
    char sess[5];
    memcpy(sess, p, 4);
    sess[4] = 0;
    if (!sl_session_num(sess)) return false;
    p += 4;
    if (!*p || (p[0] == '/' && !p[1])) {
        *isDir = true;
        snprintf(out, n, "%s/log/%s", root, sess);
        return true;
    }
    if (*p != '/') return false;
    p++;
    size_t l = strlen(p);
    if (!l || l > 30 || p[0] == '.' || strstr(p, "..")) return false;
    for (const char *t = p; *t; t++)
        if (!((*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') || (*t >= '0' && *t <= '9') || *t == '.' || *t == '-' ||
              *t == '_'))
            return false;
    *isDir = false;
    snprintf(out, n, "%s/log/%s/%s", root, sess, p);
    return true;
}

/* ------------------------------------------------------------- flights */
static bool posOk(double la, double lo) { return (la != 0 || lo != 0) && la >= -90 && la <= 90 && lo >= -180 && lo <= 180; }

void sl_flights_init(SlFlights *t, const SlMem *mem)
{
    memset(t, 0, sizeof *t);
    t->mem = mem;
    t->next = 1;
}

/* A point onto a path once it moved 3 m; the path grows as it fills. */
static void addPt(const SlMem *m, SlPt *&pts, uint32_t &n, uint32_t &cap, uint32_t &lost, double la, double lo)
{
    if (n && sl_dist_m(pts[n - 1].lat / 1e7, pts[n - 1].lon / 1e7, la, lo) < 3.0) return;
    if (n == cap) {
        uint32_t nc = cap ? cap * 2 : 64;
        SlPt *p = (SlPt *)m->grow(pts, nc * sizeof(SlPt));
        if (!p) {
            lost++;
            return;
        }
        pts = p;
        cap = nc;
    }
    pts[n].lat = (int32_t)lround(la * 1e7);
    pts[n].lon = (int32_t)lround(lo * 1e7);
    n++;
}

static bool inAir(const SlFlight *x, uint32_t now) { return x->used && !x->ended && now - x->lastMs < SL_FL_GAP_MS; }

/* A free flight: one done before, else a new one (the table grows). */
static SlFlight *freeSlot(SlFlights *t)
{
    for (uint32_t i = 0; i < t->n; i++)
        if (!t->f[i]->used) return t->f[i];
    if (t->n == t->cap) {
        uint32_t nc = t->cap ? t->cap * 2 : 8;
        SlFlight **p = (SlFlight **)t->mem->grow(t->f, nc * sizeof(SlFlight *));
        if (!p) return nullptr;
        t->f = p;
        t->cap = nc;
    }
    SlFlight *f = (SlFlight *)t->mem->grow(nullptr, sizeof(SlFlight));
    if (!f) return nullptr;
    memset(f, 0, sizeof *f);
    t->f[t->n++] = f;
    return f;
}

SlFlight *sl_flight_add(SlFlights *t, const SlDrone &d, uint32_t now, int64_t utcMs)
{
    SlFlight *f = nullptr;
    for (uint32_t i = 0; i < t->n && !f; i++) {
        SlFlight *x = t->f[i];
        if (!inAir(x, now)) continue;
        if (!strcasecmp(x->mac, d.mac)) f = x;
        for (int k = 0; k < x->nmacs && !f; k++)
            if (!strcasecmp(x->macs[k], d.mac)) f = x;
    }
    if (!f && d.id[0]) {                         /* the same aircraft's ID on another address: the same drone */
        for (uint32_t i = 0; i < t->n && !f; i++) {
            SlFlight *x = t->f[i];
            /* never by a CAA registration or a made-up number (rid_serial.h) */
            if (!inAir(x, now) || !rid_same_aircraft(x->id, x->idType, d.id, d.idType)) continue;
            f = x;
            if (x->nmacs < 3) cpy(x->macs[x->nmacs++], d.mac, sizeof x->macs[0]);
        }
    }
    if (!f) {
        f = freeSlot(t);
        if (!f) return nullptr;
        memset(f, 0, sizeof *f);
        f->used = true;
        f->num = t->next++;
        cpy(f->mac, d.mac, sizeof f->mac);
        f->firstMs = now;
        f->firstUtc = utcMs;
        f->rssiMin = f->rssiMax = d.rssi;
    }
    f->lastMs = now;
    if (utcMs) {
        f->lastUtc = utcMs;
        if (!f->firstUtc) f->firstUtc = utcMs - (int64_t)(now - f->firstMs);   /* the clock came mid-flight */
    }
    f->reports++;
    if (d.rssi < f->rssiMin) f->rssiMin = d.rssi;
    if (d.rssi > f->rssiMax) f->rssiMax = d.rssi;
    if (d.id[0] && !f->id[0]) cpy(f->id, d.id, sizeof f->id);
    if (d.has & SL_H_BASIC) {
        f->uaType = d.uaType;
        f->idType = d.idType;
    }
    if (d.op[0]) cpy(f->op, d.op, sizeof f->op);
    if (d.desc[0]) cpy(f->desc, d.desc, sizeof f->desc);
    if (d.node[0]) {
        bool have = false;
        for (int k = 0; k < f->nnodes; k++) have = have || !strcmp(f->nodes[k], d.node);
        if (!have && f->nnodes < 4) cpy(f->nodes[f->nnodes++], d.node, sizeof f->nodes[0]);
    }
    if ((d.has & SL_H_LOC) && posOk(d.lat, d.lon)) {
        if (!f->hasPos) {
            f->lat0 = f->alat = d.lat;
            f->lon0 = f->alon = d.lon;
            f->hasPos = true;
        } else {
            double m = sl_dist_m(f->alat, f->alon, d.lat, d.lon);
            if (m >= 3.0) {                      /* hovering GPS noise is not distance flown */
                f->dist += (float)m;
                f->alat = d.lat;
                f->alon = d.lon;
            }
        }
        f->lat1 = d.lat;
        f->lon1 = d.lon;
        if (d.alt > -999 && d.alt < 30000 && (!f->altSeen || d.alt > f->maxAlt)) {
            f->maxAlt = d.alt;
            f->altSeen = true;
        }
        if (d.hagl > -999 && d.hagl < 30000 && (!f->haglSeen || d.hagl > f->maxHagl)) {
            f->maxHagl = d.hagl;
            f->haglSeen = true;
        }
        if (d.spd >= 0 && d.spd < 254 && d.spd > f->maxSpd) f->maxSpd = d.spd;
        addPt(t->mem, f->pts, f->npts, f->ptsCap, f->lost, d.lat, d.lon);
    }
    if ((d.has & SL_H_SYS) && posOk(d.plat, d.plon)) {
        f->hasPilot = true;
        f->plat = d.plat;
        f->plon = d.plon;
        addPt(t->mem, f->pp, f->npp, f->ppCap, f->lost, d.plat, d.plon);
    }
    if (f->hasPos && f->hasPilot) {
        float m = (float)sl_dist_m(f->lat1, f->lon1, f->plat, f->plon);
        if (m > f->maxFromPilot) f->maxFromPilot = m;
    }
    return f;
}

SlFlight *sl_flight_end_due(SlFlights *t, uint32_t now, bool all)
{
    for (uint32_t i = 0; i < t->n; i++) {
        SlFlight *x = t->f[i];
        if (!x->used || x->ended || (!all && now - x->lastMs < SL_FL_GAP_MS)) continue;
        x->ended = true;
        x->endSeq = ++t->endSeq;
        return x;
    }
    return nullptr;
}

SlFlight *sl_flight_waiting(SlFlights *t)
{
    SlFlight *o = nullptr;
    for (uint32_t i = 0; i < t->n; i++) {
        SlFlight *x = t->f[i];
        if (x->used && x->ended && (!o || x->endSeq < o->endSeq)) o = x;
    }
    return o;
}

void sl_flight_done(SlFlights *t, SlFlight *f)
{
    if (!f) return;
    t->mem->free(f->pts);
    t->mem->free(f->pp);
    f->pts = f->pp = nullptr;
    f->npts = f->ptsCap = f->npp = f->ppCap = 0;
    f->used = f->ended = false;
}

int sl_flights_up(const SlFlights *t)
{
    int n = 0;
    for (uint32_t i = 0; i < t->n; i++) n += t->f[i]->used && !t->f[i]->ended;
    return n;
}

int sl_flights_ending(const SlFlights *t)
{
    int n = 0;
    for (uint32_t i = 0; i < t->n; i++) n += t->f[i]->used && t->f[i]->ended;
    return n;
}

const char *sl_ua_name(uint8_t t)
{
    static const char *const k[] = { "none", "aeroplane", "multirotor", "gyroplane", "hybrid lift", "ornithopter",
                                     "glider", "kite", "free balloon", "captive balloon", "airship", "parachute",
                                     "rocket", "tethered", "ground obstacle", "other" };
    return t < sizeof k / sizeof k[0] ? k[t] : "other";
}

int sl_flight_row(char *out, size_t cap, const SlFlight &f, const char *alias, const char *faaMake,
                  const char *faaModel, const char *faaStatus)
{
    SlBuf b;
    sb_init(&b, out, cap);
    sb_f(&b, "%u,", f.num);
    sb_iso(&b, f.firstUtc);
    sb_raw(&b, ",", 1);
    sb_iso(&b, f.lastUtc);
    sb_f(&b, ",%.1f,", (f.lastMs - f.firstMs) / 1000.0);
    sb_csv(&b, f.id);
    sb_f(&b, ",%s,", f.mac);
    sb_csv(&b, alias);
    sb_raw(&b, ",", 1);
    sb_csv(&b, sl_ua_name(f.uaType));
    sb_raw(&b, ",", 1);
    sb_csv(&b, f.op);
    sb_raw(&b, ",", 1);
    sb_csv(&b, f.desc);
    sb_f(&b, ",%lu,", (unsigned long)f.reports);
    if (f.hasPos) sb_f(&b, "%.7f,%.7f,%.7f,%.7f,", f.lat0, f.lon0, f.lat1, f.lon1);
    else sb_str(&b, ",,,,");
    if (f.altSeen) sb_f(&b, "%.0f", (double)f.maxAlt);
    sb_raw(&b, ",", 1);
    if (f.haglSeen) sb_f(&b, "%.0f", (double)f.maxHagl);
    sb_f(&b, ",%.1f,%.0f,", (double)f.maxSpd, (double)f.dist);
    if (f.hasPilot) sb_f(&b, "%.7f,%.7f,", f.plat, f.plon);
    else sb_str(&b, ",,");
    if (f.hasPos && f.hasPilot) sb_f(&b, "%.0f", (double)f.maxFromPilot);
    sb_f(&b, ",%d,%d,", f.rssiMin, f.rssiMax);
    for (int i = 0; i < f.nnodes; i++) sb_f(&b, "%s%s", i ? " " : "", f.nodes[i]);
    sb_raw(&b, ",", 1);
    for (int i = 0; i < f.nmacs; i++) sb_f(&b, "%s%s", i ? " " : "", f.macs[i]);
    sb_raw(&b, ",", 1);
    sb_csv(&b, faaMake);
    sb_raw(&b, ",", 1);
    sb_csv(&b, faaModel);
    sb_raw(&b, ",", 1);
    sb_csv(&b, faaStatus);
    sb_f(&b, ",%lu,%lu\n", (unsigned long)f.firstMs, (unsigned long)f.lastMs);
    return b.over ? 0 : (int)b.n;
}

/* ----------------------------------------------------------------- KML */
void sl_kml_head(char *out, size_t n, const char *session)
{
    snprintf(out, n,
             "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\">\n<Document>\n"
             "<name>OUI SPY Recon flights, session %s</name>\n",
             session);
}

const char *sl_kml_foot(void) { return "</Document>\n</kml>\n"; }

/* The app's neon palette as KML colours (aabbggrr): a drone keeps its colour. */
static const char *kmlColor(const char *key)
{
    static const char *const k[] = { "ffa83dff", "ffd6e62e", "ff9aff3d", "ff47b5ff", "fffa8ba7", "ff4794ff", "ffffc85c", "ff5e4dff" };
    uint32_t h = 2166136261u;
    for (; key && *key; key++) h = (h ^ (uint8_t)*key) * 16777619u;
    return k[h % (sizeof k / sizeof k[0])];
}

#define KML_BATCH 48                 /* path points a piece (28 bytes each at most) */

static void kmlData(SlBuf *b, const char *name, const char *value)
{
    if (!value || !*value) return;
    sb_f(b, "<Data name=\"%s\"><value>", name);
    sb_xml(b, value);
    sb_str(b, "</value></Data>\n");
}

static void kmlPoint(SlBuf *b, const char *name, unsigned num, const char *icon, const char *col, double la, double lo)
{
    sb_f(b, "<Placemark><name>%s %u</name><Style><IconStyle><color>%s</color><scale>1.2</scale><Icon><href>"
            "http://maps.google.com/mapfiles/kml/shapes/%s.png</href></Icon></IconStyle></Style>"
            "<Point><coordinates>%.7f,%.7f,0</coordinates></Point></Placemark>\n",
         name, num, col, icon, lo, la);
}

static void kmlPathHead(SlBuf *b, const char *name, unsigned num, const char *col, int width)
{
    sb_f(b, "<Placemark><name>%s %u</name><Style><LineStyle><color>%s</color><width>%d</width></LineStyle></Style>"
            "<LineString><tessellate>1</tessellate><coordinates>",
         name, num, col, width);
}

/* A piece queued whole when there is room (false: try again later). Pieces are not
 * counted as records; the folder's last one is. */
static bool kmlPut(SlCore *c, const SlBuf &b, uint32_t now, bool last)
{
    if (b.over || sl_free(c, SLF_KML) < b.n) return false;
    if (!sl_begin(c, SLF_KML, b.n)) return false;
    sl_add(c, b.p, b.n);
    uint32_t lines = c->f[SLF_KML].lines;
    if (!sl_commit(c, now)) return false;
    if (!last) c->f[SLF_KML].lines = lines;
    return true;
}

void sl_kml_begin(SlCore *c, SlKml *k, SlFlight *f, const char *alias)
{
    k->f = f;
    cpy(k->alias, alias ? alias : "", sizeof k->alias);
    k->stage = 0;
    k->i = 0;
    c->f[SLF_KML].hold = true;              /* no footer until the folder is whole */
}

bool sl_kml_step(SlCore *c, SlKml *k, uint32_t now)
{
    if (c->f[SLF_KML].cut) {                     /* the card lost the folder's start: from the top */
        c->f[SLF_KML].cut = false;
        k->stage = 0;
        k->i = 0;
        c->f[SLF_KML].hold = k->f != nullptr;
    }
    if (!k->f) return true;
    if (!k->buf) return false;
    const SlFlight &f = *k->f;
    const char *who = f.id[0] ? f.id : f.mac;
    const char *col = kmlColor(who);
    SlBuf b;
    for (int guard = 0; guard < 12; guard++) {
        sb_init(&b, k->buf, SL_KML_PIECE);
        switch (k->stage) {
        case 0: {                                /* the folder: its name and what Remote ID said */
            char v[48];
            SlBuf vb;
            sb_str(&b, "<Folder>\n<name>");
            char nm[160];
            SlBuf nb;
            sb_init(&nb, nm, sizeof nm);
            sb_f(&nb, "Flight %u ", f.num);
            if (k->alias[0]) sb_f(&nb, "%s ", k->alias);
            sb_str(&nb, who);
            if (f.firstUtc) {
                int y, mo, d, h, mi, s;
                sl_civil(f.firstUtc / 1000, &y, &mo, &d, &h, &mi, &s);
                sb_f(&nb, " (%04d-%02d-%02d %02d:%02d:%02dZ)", y, mo, d, h, mi, s);
            }
            sb_xml(&b, nm);
            sb_str(&b, "</name>\n<ExtendedData>\n");
            kmlData(&b, "serial", f.id);
            kmlData(&b, "mac", f.mac);
            kmlData(&b, "alias", k->alias);
            kmlData(&b, "type", sl_ua_name(f.uaType));
            kmlData(&b, "operator", f.op);
            kmlData(&b, "self_id", f.desc);
            sb_init(&vb, v, sizeof v);
            sb_iso(&vb, f.firstUtc);
            kmlData(&b, "start", v);
            sb_init(&vb, v, sizeof v);
            sb_iso(&vb, f.lastUtc);
            kmlData(&b, "end", v);
            snprintf(v, sizeof v, "%.0f", (f.lastMs - f.firstMs) / 1000.0);
            kmlData(&b, "duration_s", v);
            snprintf(v, sizeof v, "%lu", (unsigned long)f.reports);
            kmlData(&b, "reports", v);
            if (f.altSeen) {
                snprintf(v, sizeof v, "%.0f", (double)f.maxAlt);
                kmlData(&b, "max_alt_m", v);
            }
            if (f.haglSeen) {
                snprintf(v, sizeof v, "%.0f", (double)f.maxHagl);
                kmlData(&b, "max_height_m", v);
            }
            snprintf(v, sizeof v, "%.1f", (double)f.maxSpd);
            kmlData(&b, "max_speed_ms", v);
            snprintf(v, sizeof v, "%.0f", (double)f.dist);
            kmlData(&b, "distance_m", v);
            if (f.hasPos && f.hasPilot) {
                snprintf(v, sizeof v, "%.0f", (double)f.maxFromPilot);
                kmlData(&b, "max_from_pilot_m", v);
            }
            snprintf(v, sizeof v, "%d to %d", f.rssiMin, f.rssiMax);
            kmlData(&b, "rssi", v);
            sb_str(&b, "</ExtendedData>\n");
            if (!kmlPut(c, b, now, false)) return false;
            k->stage = f.hasPos ? 1 : f.hasPilot ? 7 : 8;
            break;
        }
        case 1:                                  /* the drone's path */
            kmlPathHead(&b, "Flight path", f.num, col, 3);
            if (!kmlPut(c, b, now, false)) return false;
            k->stage = 2;
            k->i = 0;
            break;
        case 4:                                  /* the pilot's path */
            kmlPathHead(&b, "Pilot path", f.num, col, 2);
            if (!kmlPut(c, b, now, false)) return false;
            k->stage = 5;
            k->i = 0;
            break;
        case 2:
        case 5: {                                /* its points, a batch a piece */
            const SlPt *p = k->stage == 2 ? f.pts : f.pp;
            uint32_t n = k->stage == 2 ? f.npts : f.npp, i = k->i;
            for (; i < n && i - k->i < KML_BATCH; i++) sb_f(&b, "%.7f,%.7f,0 ", p[i].lon / 1e7, p[i].lat / 1e7);
            bool end = i >= n;
            /* the path ends where the drone was last, whatever points were kept */
            if (end && k->stage == 2 &&
                (!n || p[n - 1].lat != (int32_t)lround(f.lat1 * 1e7) || p[n - 1].lon != (int32_t)lround(f.lon1 * 1e7)))
                sb_f(&b, "%.7f,%.7f,0", f.lon1, f.lat1);
            if (b.n && !kmlPut(c, b, now, false)) return false;
            k->i = i;
            if (end) k->stage++;
            break;
        }
        case 3:                                  /* the path's end, where the drone started and ended */
            sb_str(&b, "</coordinates></LineString></Placemark>\n");
            kmlPoint(&b, "Drone start", f.num, "airports", col, f.lat0, f.lon0);
            kmlPoint(&b, "Drone end", f.num, "heliport", col, f.lat1, f.lon1);
            if (!kmlPut(c, b, now, false)) return false;
            k->stage = !f.hasPilot ? 8 : f.npp > 1 ? 4 : 7;
            break;
        case 6:
            sb_str(&b, "</coordinates></LineString></Placemark>\n");
            if (!kmlPut(c, b, now, false)) return false;
            k->stage = 7;
            break;
        case 7:                                  /* where the pilot was last */
            kmlPoint(&b, "Pilot", f.num, "man", col, f.plat, f.plon);
            if (!kmlPut(c, b, now, false)) return false;
            k->stage = 8;
            break;
        case 8:
            sb_str(&b, "</Folder>\n");
            if (!kmlPut(c, b, now, true)) return false;
            c->f[SLF_KML].hold = false;          /* whole: the footer can follow it */
            k->stage = 9;
            break;
        default:                                 /* on the card, footer and all */
            if (sl_waiting(c, SLF_KML) || !c->f[SLF_KML].footer) return false;
            k->f = nullptr;
            return true;
        }
    }
    return false;
}

/* ---------------------------------------------------------------- rows */
static void rowTime(SlBuf *b, int64_t utcMs, uint32_t up)
{
    sb_iso(b, utcMs);
    sb_f(b, ",%lu,", (unsigned long)up);
}

static void here3(SlBuf *b, const SlHere &h)
{
    if (h.ok) sb_f(b, "%.7f,%.7f,%.1f", h.lat, h.lon, (double)h.acc);
    else sb_str(b, ",,");
}

/* A value Remote ID marks as known (its invalid ones lie outside lo..hi), else nothing. */
static void known(SlBuf *b, float v, float lo, float hi, const char *fmt)
{
    if (v > lo && v < hi) sb_f(b, fmt, (double)v);
}

int sl_drone_row(char *out, size_t cap, const SlDrone &d, int64_t utcMs, uint32_t up, unsigned flight,
                 const char *alias, const char *faaJson, const SlHere &rx)
{
    bool loc = (d.has & SL_H_LOC) && posOk(d.lat, d.lon);
    bool sys = (d.has & SL_H_SYS) && posOk(d.plat, d.plon);
    SlBuf b;
    sb_init(&b, out, cap);
    /* drone-mesh-mapper's eleven, as it writes them (0 for a position not sent) */
    sb_iso(&b, utcMs);
    sb_raw(&b, ",", 1);
    sb_csv(&b, alias);
    sb_f(&b, ",%s,%d,", d.mac, d.rssi);
    if (loc) {
        sb_f(&b, "%.7f,%.7f,", d.lat, d.lon);
        known(&b, d.alt, -999, 30000, "%.0f");
        sb_raw(&b, ",", 1);
    } else {
        sb_str(&b, "0,0,,");
    }
    if (sys) sb_f(&b, "%.7f,%.7f,", d.plat, d.plon);
    else sb_str(&b, "0,0,");
    sb_csv(&b, d.id);
    sb_raw(&b, ",", 1);
    sb_csv(&b, faaJson && *faaJson ? faaJson : "{}");
    /* then the rest Remote ID says */
    static const char *const k_src[] = { "wifi", "nan", "ble" };
    sb_f(&b, ",%u,%lu,%s,%s,%u,%u,", flight, (unsigned long)up, d.node, d.src < 3 ? k_src[d.src] : "?", d.idType,
         d.uaType);
    if (loc) {
        known(&b, d.hagl, -999, 30000, "%.0f");
        sb_raw(&b, ",", 1);
        known(&b, d.altBaro, -999, 30000, "%.0f");
        sb_raw(&b, ",", 1);
        known(&b, d.spd, -1, 254, "%.2f");
        sb_raw(&b, ",", 1);
        known(&b, d.vspd, -62, 62, "%.2f");
        sb_raw(&b, ",", 1);
        known(&b, d.hdg, -1, 360.5f, "%.1f");
        sb_f(&b, ",%u,", d.status);
    } else {
        sb_str(&b, ",,,,,,");
    }
    if (sys) known(&b, d.palt, -999, 30000, "%.0f");
    sb_raw(&b, ",", 1);
    sb_csv(&b, d.op);
    sb_raw(&b, ",", 1);
    sb_csv(&b, d.desc);
    sb_raw(&b, ",", 1);
    if (rx.ok) sb_f(&b, "%.7f,%.7f", rx.lat, rx.lon);
    else sb_raw(&b, ",", 1);
    sb_raw(&b, "\n", 1);
    return b.over ? 0 : (int)b.n;
}

const char *sl_det_type(uint8_t t)
{
    /* 12, SENSE: a mesh sensor's detection (lib/oui_mesh/src/sense_core.h SENSE_DTYPE) */
    static const char *const k[] = { "OUI", "MAC", "CID", "SVC", "NAME", "META", "PROBE", "BEACON", "UUID", "MFR", "PFX", "PAT", "SENSE" };
    return t < sizeof k / sizeof k[0] ? k[t] : "OUI";
}

int sl_det_row(char *out, size_t cap, int64_t utcMs, uint32_t up, bool update, const char *node, const char *mac,
               const char *alias, uint8_t type, const char *match, const char *desc, int rssi, bool wifi, bool muted,
               const SlHere &h, const char *pos)
{
    char ds[48];
    cpy(ds, desc, sizeof ds);
    if (char *t = strstr(ds, "[mesh ")) {
        *t = 0;
        for (int k = (int)strlen(ds) - 1; k >= 0 && ds[k] == ' '; --k) ds[k] = 0;
    }
    char m[18];
    cpy(m, mac, sizeof m);
    for (char *p = m; *p; ++p)
        if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    SlBuf b;
    sb_init(&b, out, cap);
    rowTime(&b, utcMs, up);
    sb_str(&b, update ? "update," : "new,");
    sb_csv(&b, node);
    sb_raw(&b, ",", 1);
    sb_csv(&b, m);
    sb_raw(&b, ",", 1);
    sb_csv(&b, alias);
    sb_f(&b, ",%s,", sl_det_type(type));
    sb_csv(&b, match);
    sb_raw(&b, ",", 1);
    sb_csv(&b, ds);
    sb_f(&b, ",%d,%s,%d,", rssi, wifi ? "wifi" : "ble", muted ? 1 : 0);
    here3(&b, h);
    sb_raw(&b, ",", 1);
    sb_str(&b, h.ok && pos ? pos : "");
    sb_raw(&b, "\n", 1);
    return b.over ? 0 : (int)b.n;
}

int sl_node_row(char *out, size_t cap, int64_t utcMs, uint32_t up, const char *node, const char *alias, bool self,
                double lat, double lon, float acc, unsigned sats, const char *src)
{
    SlBuf b;
    sb_init(&b, out, cap);
    rowTime(&b, utcMs, up);
    sb_csv(&b, node);
    sb_raw(&b, ",", 1);
    sb_csv(&b, alias);
    sb_f(&b, ",%d,%.7f,%.7f,%.1f,%u,", self ? 1 : 0, lat, lon, (double)acc, sats);
    sb_csv(&b, src);
    sb_raw(&b, "\n", 1);
    return b.over ? 0 : (int)b.n;
}

int sl_fpv_row(char *out, size_t cap, int64_t utcMs, uint32_t up, bool lock, const char *ch, unsigned mhz,
               unsigned level, const SlHere &h)
{
    SlBuf b;
    sb_init(&b, out, cap);
    rowTime(&b, utcMs, up);
    sb_str(&b, lock ? "lock," : "lost,");
    sb_csv(&b, ch);
    sb_f(&b, ",%u,%u,", mhz, level);
    here3(&b, h);
    sb_raw(&b, "\n", 1);
    return b.over ? 0 : (int)b.n;
}

int sl_probe_row(char *out, size_t cap, int64_t utcMs, uint32_t up, const char *json, size_t len, const SlHere &h)
{
    char mac[24], ssid[40], band[8];
    double rssi = 0, ch = 0;
    if (!sl_jstr(json, len, "mac", mac, sizeof mac)) return 0;
    if (!sl_jstr(json, len, "ssid", ssid, sizeof ssid)) ssid[0] = 0;
    if (!sl_jstr(json, len, "band", band, sizeof band)) band[0] = 0;
    sl_jnum(json, len, "rssi", &rssi);
    sl_jnum(json, len, "ch", &ch);
    SlBuf b;
    sb_init(&b, out, cap);
    rowTime(&b, utcMs, up);
    sb_csv(&b, mac);
    sb_raw(&b, ",", 1);
    sb_csv(&b, ssid);
    sb_f(&b, ",%d,%d,", (int)rssi, (int)ch);
    sb_csv(&b, band);
    sb_raw(&b, ",", 1);
    here3(&b, h);
    sb_raw(&b, "\n", 1);
    return b.over ? 0 : (int)b.n;
}

int sl_event_row(char *out, size_t cap, int64_t utcMs, uint32_t up, const char *event, const char *detail)
{
    SlBuf b;
    sb_init(&b, out, cap);
    rowTime(&b, utcMs, up);
    sb_csv(&b, event);
    sb_raw(&b, ",", 1);
    sb_csv(&b, detail);
    sb_raw(&b, "\n", 1);
    return b.over ? 0 : (int)b.n;
}

bool sl_put_json(SlCore *c, int f, const char *line, size_t len, const char *fields, uint32_t now)
{
    const char *o = line ? (const char *)memchr(line, '{', len) : nullptr;
    if (!o) return false;
    const char *body = o + 1;
    size_t rest = len - (size_t)(body - line);
    while (rest && (body[rest - 1] == '\n' || body[rest - 1] == '\r' || body[rest - 1] == ' ')) rest--;
    while (rest && body[0] == ' ') body++, rest--;
    if (rest < 2 || body[rest - 1] != '}' || body[0] == '}') return false;
    size_t fl = fields ? strlen(fields) : 0;
    if (!sl_begin(c, f, 1 + fl + rest + 1)) return false;
    sl_add(c, "{", 1);
    sl_add(c, fields, fl);
    sl_add(c, body, rest);
    sl_add(c, "\n", 1);
    return sl_commit(c, now);
}
