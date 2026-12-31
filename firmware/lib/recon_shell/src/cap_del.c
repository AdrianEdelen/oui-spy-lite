/*
 * cap_del.c - `capdel *`'s card part (cap_del.h): the names, the removals a pass at a time, the
 * lines. No hardware: mode_ctl.cpp gives it the card, test/host/cap_del_test.cpp a folder.
 */
#include "cap_del.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

bool capdel_is_capture(const char *name)
{
    size_t l = name ? strlen(name) : 0;
    if (l < 6 || l > 36) return false;
    return !strcasecmp(name + l - 5, ".pcap") || (l >= 8 && !strcasecmp(name + l - 7, ".pcapng"));
}

static void put_name(char *dst, const char *src)
{
    size_t k = 0;
    for (; src && src[k] && k + 1 < CAPDEL_NAME; k++) dst[k] = src[k];
    dst[k] = 0;
}

void capdel_keep(CapDel *d, const char *name, const char *why)
{
    if (d->nkept < CAPDEL_KEEP) {
        put_name(d->kept[d->nkept], name);
        d->why[d->nkept] = why ? why : "";
    }
    d->nkept++;
}

bool capdel_add(CapDel *d, const char *name, void *(*grow)(void *p, size_t n))
{
    if (!capdel_is_capture(name)) return false;
    if (d->n == d->cap) {
        int more = d->cap ? d->cap * 2 : 64;
        if (more > 1 << 20) return false;
        char *p = (char *)grow(d->names, (size_t)more * CAPDEL_NAME);
        if (!p) return false;
        d->names = p;
        d->cap = more;
    }
    put_name(d->names + (size_t)d->n++ * CAPDEL_NAME, name);
    return true;
}

bool capdel_step(CapDel *d, const CapDelCard *card, uint32_t budget_ms)
{
    uint32_t t0 = card->ms();
    for (int did = 0; d->i < d->n && (did == 0 || card->ms() - t0 < budget_ms); did++) {
        if (!card->ready()) {               /* the card went: what is left stays on it */
            d->failed += d->n - d->i;
            d->i = d->n;
            break;
        }
        const char *name = d->names + (size_t)d->i++ * CAPDEL_NAME;
        const char *why = card->busy ? card->busy(name) : NULL;
        if (why) {
            capdel_keep(d, name, why);
            continue;
        }
        int r = card->remove(name);
        if (r == 0) d->gone++;
        else if (r < 0) d->failed++;        /* 1: not there (another capdel took it) */
    }
    return d->i >= d->n;
}

/* ------------------------------------------------------------------ lines */
typedef struct {
    char *out;
    size_t n, len;                          /* len: what the line needs so far */
} Line;

static void add(Line *l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void add(Line *l, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *at = l->len < l->n ? l->out + l->len : NULL;
    int w = vsnprintf(at, at ? l->n - l->len : 0, fmt, ap);
    va_end(ap);
    if (w > 0) l->len += (size_t)w;
}

/* A JSON string's body: a name as FAT keeps it (no quote or backslash there; escaped anyway). */
static void add_json(Line *l, const char *s, size_t max)
{
    for (size_t k = 0; s[k] && k < max; k++) {
        unsigned char c = (unsigned char)s[k];
        if (c == '"' || c == '\\') add(l, "\\%c", c);
        else if (c < 0x20) add(l, "\\u%04x", c);
        else add(l, "%c", c);
    }
}

static int done(Line *l)
{
    if (l->n) l->out[l->len < l->n ? l->len : l->n - 1] = 0;
    return (int)l->len;
}

static int named(const CapDel *d) { return d->nkept < CAPDEL_KEEP ? d->nkept : CAPDEL_KEEP; }

int capdel_progress_line(const CapDel *d, char *out, size_t n)
{
    Line l = { out, n, 0 };
    add(&l, "CAPDEL {\"deleted\":%d,\"left\":%d}", d->gone, d->n - d->i);
    return done(&l);
}

int capdel_done_line(const CapDel *d, char *out, size_t n)
{
    Line l = { out, n, 0 };
    add(&l, "CAPDEL {\"deleted\":%d,\"left\":%d,\"failed\":%d,\"kept\":[", d->gone, d->n - d->i, d->failed);
    for (int k = 0; k < named(d); k++) {
        add(&l, "%s{\"name\":\"", k ? "," : "");
        add_json(&l, d->kept[k], 36);
        add(&l, "\",\"why\":\"");
        add_json(&l, d->why[k], 24);
        add(&l, "\"}");
    }
    add(&l, "],\"done\":true}");
    return done(&l);
}

int capdel_ok_line(const CapDel *d, char *out, size_t n)
{
    Line l = { out, n, 0 };
    add(&l, "OK capdel * %d deleted", d->gone);
    if (d->nkept) {
        add(&l, ", %d kept (", d->nkept);
        for (int k = 0; k < named(d); k++) add(&l, "%s%.36s %.24s", k ? ", " : "", d->kept[k], d->why[k]);
        add(&l, ")");
    }
    if (d->failed) add(&l, ", %d failed", d->failed);
    return done(&l);
}
