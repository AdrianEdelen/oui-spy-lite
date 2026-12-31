/*
 * rb_pace.cpp - paced console answers. See rb_pace.h.
 */
#include "rb_pace.h"

#include <esp_heap_caps.h>
#include <stdarg.h>
#include <string.h>

#include "rb_ble.h"
#include "rb_mesh.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console (and what MCP keeps) */

bool rb_pace_up(uint8_t to)
{
    if (to == RBM_SRC_BLE) return rb_ble_ready();
    return to == RBM_SRC_USB && Serial.usb();
}

bool rb_pace_room(uint8_t to, size_t n)
{
    if (to == RBM_SRC_BLE) return rb_ble_queued() < RB_PACE_BLE_QUEUED && rb_ble_room() > n;
    return rb_out_usb_room() >= RB_PACE_USB_FREE + n;
}

void rb_pace_send(uint8_t to, const char *s, size_t n)
{
    if (!n) return;
    if (to == RBM_SRC_BLE) rb_ble_text((const uint8_t *)s, n);
    else rb_out_usb_packet((const uint8_t *)s, n);
}

size_t rb_json_esc(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    if (!cap) return 0;
    for (; s && *s;) {
        uint8_t c = (uint8_t)*s;
        if (c == '"' || c == '\\') {
            if (n + 3 > cap) break;
            out[n++] = '\\';
            out[n++] = (char)c;
            s++;
        } else if (c < 0x20) {
            if (n + 7 > cap) break;
            n += snprintf(out + n, cap - n, "\\u%04x", c);
            s++;
        } else if (c < 0x80) {
            if (n + 2 > cap) break;
            out[n++] = (char)c;
            s++;
        } else {                                 /* a UTF-8 character goes whole or not at all */
            size_t k = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            size_t have = 1;
            while (have < k && ((uint8_t)s[have] & 0xC0) == 0x80) have++;
            if (n + have + 1 > cap) break;
            memcpy(out + n, s, have);
            n += have;
            s += have;
        }
    }
    out[n] = 0;
    return n;
}

/* ------------------------------------------------------------------ the lists */
#define JOBS 6                          /* each list on each link */

struct Job {
    uint8_t to;                         /* RBM_SRC_USB / RBM_SRC_BLE; 0: a free slot */
    char verb[12];
    char *buf;                          /* the lines (PSRAM), each ending in '\n' */
    size_t len, off;                    /* bytes in buf, bytes sent */
    char tail[64];                      /* "OK <verb> <n>\n" (or the verb's own, rb_list_end_line), sent last */
    uint32_t order;                     /* the order the lists were asked in */
};

static Job *s_job;                      /* [JOBS], PSRAM (internal RAM is Bluetooth's and Wi-Fi's) */
static uint32_t s_order;

static bool jobsAlloc(void)
{
    if (!s_job) s_job = (Job *)heap_caps_calloc(JOBS, sizeof(Job), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_job != nullptr;
}

static struct {
    bool on, now;                       /* now: printed as built (the Recon itself, MCP) */
    uint8_t to;
    char verb[12];
    char *buf;
    size_t len, cap;
    int n;
    bool cut;
} s_b;

static void jobFree(Job &j)
{
    heap_caps_free(j.buf);
    memset(&j, 0, sizeof j);
}

static bool grow(size_t want)
{
    if (want <= s_b.cap) return true;
    if (want > RB_LIST_MAX) return false;
    size_t cap = s_b.cap ? s_b.cap : 4096;
    while (cap < want) cap *= 2;
    if (cap > RB_LIST_MAX) cap = RB_LIST_MAX;
    char *b = (char *)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b) return false;
    if (s_b.len) memcpy(b, s_b.buf, s_b.len);
    heap_caps_free(s_b.buf);
    s_b.buf = b;
    s_b.cap = cap;
    return true;
}

void rb_list_begin(const char *verb)
{
    if (s_b.on) heap_caps_free(s_b.buf);  /* one never ended: dropped */
    memset(&s_b, 0, sizeof s_b);
    s_b.on = true;
    snprintf(s_b.verb, sizeof s_b.verb, "%s", verb ? verb : "list");
    s_b.to = rbmesh_console_src();
    s_b.now = (s_b.to != RBM_SRC_USB && s_b.to != RBM_SRC_BLE) || rb_out_capturing() || !jobsAlloc();
}

void rb_list_printf(const char *fmt, ...)
{
    if (!s_b.on) return;
    char tmp[512];
    va_list a;
    va_start(a, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, a);
    va_end(a);
    if (k <= 0) return;
    if (k >= (int)sizeof tmp) {             /* never made so long: left out, not cut in two */
        s_b.cut = true;
        return;
    }
    if (s_b.now) {
        Serial.write((const uint8_t *)tmp, (size_t)k);
        s_b.n++;
        return;
    }
    if (s_b.cut || !grow(s_b.len + (size_t)k)) {
        s_b.cut = true;
        return;
    }
    memcpy(s_b.buf + s_b.len, tmp, (size_t)k);
    s_b.len += (size_t)k;
    s_b.n++;
}

static void endWith(const char *tail, int k);

void rb_list_end(void)
{
    if (!s_b.on) return;
    char tail[sizeof(Job::tail)];
    int k = snprintf(tail, sizeof tail, "OK %s %d%s\n", s_b.verb, s_b.n, s_b.cut ? " (cut short)" : "");
    if (k >= (int)sizeof tail) k = (int)sizeof tail - 1;
    endWith(tail, k);
}

void rb_list_end_line(const char *line)
{
    if (!s_b.on) return;
    char tail[sizeof(Job::tail)];
    int k = snprintf(tail, sizeof tail, "%s\n", line ? line : "");
    if (k >= (int)sizeof tail) {               /* never so long: cut, its newline kept */
        k = (int)sizeof tail - 1;
        tail[k - 1] = '\n';
    }
    endWith(tail, k);
}

/* The list built since rb_list_begin, closed by tail (k bytes): printed now, or kept for its link. */
static void endWith(const char *tail, int k)
{
    s_b.on = false;
    if (s_b.now) {
        Serial.write((const uint8_t *)tail, (size_t)k);
        heap_caps_free(s_b.buf);
        s_b.buf = nullptr;
        return;
    }
    /* the same list on the same link replaces the one still going; else a free slot; else
     * the oldest list goes */
    Job *j = nullptr;
    for (int i = 0; i < JOBS && !j; i++)
        if (s_job[i].to == s_b.to && !strcmp(s_job[i].verb, s_b.verb)) j = &s_job[i];
    for (int i = 0; i < JOBS && !j; i++)
        if (!s_job[i].to) j = &s_job[i];
    if (!j) {
        j = &s_job[0];
        for (int i = 1; i < JOBS; i++)
            if (s_job[i].order < j->order) j = &s_job[i];
    }
    jobFree(*j);
    j->to = s_b.to;
    memcpy(j->verb, s_b.verb, sizeof j->verb);
    j->buf = s_b.buf;
    j->len = s_b.len;
    memcpy(j->tail, tail, (size_t)k + 1);
    j->order = ++s_order;
    s_b.buf = nullptr;
}

int rb_list_pending(void)
{
    int n = 0;
    for (int i = 0; s_job && i < JOBS; i++) n += s_job[i].to != 0;
    return n;
}

/* The first list still owed to link to (the order they were asked in). */
static Job *firstFor(uint8_t to)
{
    Job *f = nullptr;
    for (int i = 0; s_job && i < JOBS; i++)
        if (s_job[i].to == to && (!f || s_job[i].order < f->order)) f = &s_job[i];
    return f;
}

/* One pass for one link: whole lines while it has room, up to RB_PACE_PASS bytes. */
static void serve(uint8_t to)
{
    Job *j = firstFor(to);
    if (!j) return;
    if (!rb_pace_up(to)) {                       /* the link went: what it was owed goes */
        for (int i = 0; i < JOBS; i++)
            if (s_job[i].to == to) jobFree(s_job[i]);
        return;
    }
    size_t budget = RB_PACE_PASS;
    while (j) {
        const char *s = j->tail;
        size_t n = strlen(j->tail);
        bool last = j->off >= j->len;
        if (!last) {
            s = j->buf + j->off;
            const char *nl = (const char *)memchr(s, '\n', j->len - j->off);
            n = nl ? (size_t)(nl - s) + 1 : j->len - j->off;
        }
        if (!rb_pace_room(to, n)) return;
        rb_pace_send(to, s, n);
        if (last) {
            jobFree(*j);
            j = firstFor(to);
        } else {
            j->off += n;
        }
        if (n >= budget) return;
        budget -= n;
    }
}

void rb_list_tick(void)
{
    serve(RBM_SRC_USB);
    serve(RBM_SRC_BLE);
}
