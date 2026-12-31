/**
 * det_sig.c - the Detector's signatures read straight from an advert's bytes (det_sig.h).
 */
#include "det_sig.h"

#include <ctype.h>
#include <string.h>

/* The Bluetooth base UUID 0000xxxx-0000-1000-8000-00805F9B34FB as sent, least significant
 * byte first: bytes 0-11 fixed, 12-15 the 16- or 32-bit value. */
static const uint8_t k_base_le[12] = { 0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00 };

static uint32_t rd32(const uint8_t *d) { return (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24; }

/* A 128-bit UUID as sent (u) that is the value v on the base UUID. */
static bool base_is(const uint8_t *u, uint32_t v) { return !memcmp(u, k_base_le, sizeof(k_base_le)) && rd32(u + 12) == v; }

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* Two hex digits at s: their byte, or -1. */
static int hexbyte(const char *s)
{
    int h = hexv(s[0]), l = h < 0 ? -1 : hexv(s[1]);
    return l < 0 ? -1 : h << 4 | l;
}

/* Every AD structure in turn (type, its data and the data's length) until fn says it found what
 * it wanted. A zero length is padding (or the end of the advert's part before its scan
 * response): skipped. A structure that runs past the end ends the walk: nothing after it can be
 * read. */
typedef bool (*ad_fn)(uint8_t type, const uint8_t *d, size_t len, void *ctx);

static bool walk(const uint8_t *p, size_t n, ad_fn fn, void *ctx)
{
    if (!p) return false;
    size_t i = 0;
    while (i < n) {
        size_t len = p[i];
        if (!len) {
            ++i;
            continue;
        }
        if (i + 1 + len > n) return false;
        if (fn(p[i + 1], p + i + 2, len - 1, ctx)) return true;
        i += 1 + len;
    }
    return false;
}

/* ------------------------------------------------------------ 16-bit service UUIDs */
static bool svc16_fn(uint8_t t, const uint8_t *d, size_t len, void *ctx)
{
    const uint16_t v = *(const uint16_t *)ctx;
    switch (t) {
    case 0x02: case 0x03:                           /* 16-bit lists */
        for (size_t k = 0; k + 2 <= len; k += 2)
            if ((uint16_t)(d[k] | d[k + 1] << 8) == v) return true;
        return false;
    case 0x04: case 0x05:                           /* 32-bit lists */
        for (size_t k = 0; k + 4 <= len; k += 4)
            if (rd32(d + k) == v) return true;
        return false;
    case 0x06: case 0x07:                           /* 128-bit lists, on the base UUID */
        for (size_t k = 0; k + 16 <= len; k += 16)
            if (base_is(d + k, v)) return true;
        return false;
    case 0x16: return len >= 2 && (uint16_t)(d[0] | d[1] << 8) == v;    /* Service Data */
    case 0x20: return len >= 4 && rd32(d) == v;
    case 0x21: return len >= 16 && base_is(d, v);
    default: return false;
    }
}

bool ds_has_svc16(const uint8_t *adv, size_t n, uint16_t v) { return walk(adv, n, svc16_fn, &v); }

/* ----------------------------------------------------------- 128-bit service UUIDs */
bool ds_parse_uuid128(const char *s, uint8_t out[16])
{
    if (!s) return false;
    char h[33];
    size_t k = 0;
    for (; *s; ++s) {
        if (*s == '-') continue;
        if (hexv(*s) < 0 || k >= 32) return false;
        h[k++] = *s;
    }
    if (k != 32) return false;
    for (size_t i = 0; i < 16; ++i) out[i] = (uint8_t)hexbyte(h + 2 * i);
    return true;
}

/* u as sent (least significant byte first) is uuid in written order. */
static bool uuid_is(const uint8_t *u, const uint8_t *uuid)
{
    for (size_t i = 0; i < 16; ++i)
        if (u[15 - i] != uuid[i]) return false;
    return true;
}

static bool uuid128_fn(uint8_t t, const uint8_t *d, size_t len, void *ctx)
{
    const uint8_t *uuid = (const uint8_t *)ctx;
    if (t == 0x06 || t == 0x07) {
        for (size_t k = 0; k + 16 <= len; k += 16)
            if (uuid_is(d + k, uuid)) return true;
        return false;
    }
    return t == 0x21 && len >= 16 && uuid_is(d, uuid);
}

bool ds_has_uuid128(const uint8_t *adv, size_t n, const uint8_t uuid[16]) { return walk(adv, n, uuid128_fn, (void *)uuid); }

/* ---------------------------------------------------------------- company data */
struct mfr {
    uint16_t cid;
    const char *hex, *mask;   /* mask NULL: every bit counts */
    size_t nb;
};

static bool mfr_fn(uint8_t t, const uint8_t *d, size_t len, void *ctx)
{
    const struct mfr *m = (const struct mfr *)ctx;
    if (t != 0xFF || len < 2 + m->nb || (uint16_t)(d[0] | d[1] << 8) != m->cid) return false;
    for (size_t k = 0; k < m->nb; ++k) {
        uint8_t want = (uint8_t)hexbyte(m->hex + 2 * k);
        uint8_t mk = m->mask ? (uint8_t)hexbyte(m->mask + 2 * k) : 0xFF;
        if ((d[2 + k] & mk) != (want & mk)) return false;
    }
    return true;
}

static bool allHex(const char *s, size_t n)
{
    for (size_t i = 0; i < n; ++i)
        if (hexv(s[i]) < 0) return false;
    return true;
}

bool ds_mfr_match(const uint8_t *adv, size_t n, const char *id)
{
    if (!id || strlen(id) < 7 || id[4] != ':' || !allHex(id, 4)) return false;
    struct mfr m;
    m.cid = (uint16_t)(hexbyte(id) << 8 | hexbyte(id + 2));
    m.hex = id + 5;
    const char *slash = strchr(m.hex, '/');
    size_t hl = slash ? (size_t)(slash - m.hex) : strlen(m.hex);
    m.mask = slash ? slash + 1 : NULL;
    if (!hl || hl % 2 || !allHex(m.hex, hl)) return false;
    if (m.mask && (strlen(m.mask) != hl || !allHex(m.mask, hl))) return false;
    m.nb = hl / 2;
    return walk(adv, n, mfr_fn, &m);
}

/* ---------------------------------------------------------------- Google Find Hub */
struct fmdn {
    uint8_t frame;
    bool leOnly;
};

static bool fmdn_fn(uint8_t t, const uint8_t *d, size_t len, void *ctx)
{
    struct fmdn *f = (struct fmdn *)ctx;
    if (t == 0x01 && len >= 1) {
        f->leOnly = (d[0] & 0x04) != 0;
    } else if (t == 0x16 && len >= 3 && d[0] == 0xAA && d[1] == 0xFE) {
        size_t sd = len - 2;                         /* the frame: its type, EID and hashed flags */
        if ((d[2] == 0x40 || d[2] == 0x41) && (sd == 21 || sd == 22 || sd == 33 || sd == 34)) f->frame = d[2];
    }
    return false;                                    /* read them all: the Flags and the frame */
}

uint8_t ds_fmdn(const uint8_t *adv, size_t n)
{
    struct fmdn f = { 0, false };
    walk(adv, n, fmdn_fn, &f);
    return f.leOnly ? f.frame : 0;
}

/* ------------------------------------------------------------------- names */
bool ds_name_pattern(const char *p, const char *s)
{
    if (!p || !s) return false;
    for (; *p; ++p, ++s) {
        if (*p == '*') {
            for (const char *t = s;; ++t) {
                if (ds_name_pattern(p + 1, t)) return true;
                if (!*t) return false;
            }
        }
        if (!*s) return false;
        if (*p == '#') {
            if (hexv(*s) < 0) return false;
        } else if (*p != '?' && tolower((unsigned char)*p) != tolower((unsigned char)*s)) {
            return false;
        }
    }
    return *s == '\0';
}
