/**
 * fox_probe_core.c - a probe hunt's name, its lines and its key (fox_probe_core.h).
 */
#include "fox_probe_core.h"

#include <stdio.h>
#include <string.h>

bool fp_from_text(fp_name_t *o, const char *s, size_t len)
{
    memset(o, 0, sizeof *o);
    if (!s || len < 1 || len > FP_NAME_MAX) return false;
    memcpy(o->b, s, len);
    o->n = (uint8_t)len;
    return true;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool fp_from_hex(fp_name_t *o, const char *s, size_t len)
{
    memset(o, 0, sizeof *o);
    if (!s || len < 2 || len > 2 * FP_NAME_MAX || (len & 1)) return false;
    fp_name_t t;
    memset(&t, 0, sizeof t);
    for (size_t i = 0; i < len; i += 2) {
        int h = hexval(s[i]), l = hexval(s[i + 1]);
        if (h < 0 || l < 0) return false;
        t.b[i / 2] = (uint8_t)(h << 4 | l);
    }
    t.n = (uint8_t)(len / 2);
    *o = t;
    return true;
}

bool fp_match(const fp_name_t *t, const uint8_t *ssid, size_t n)
{
    return t && t->n && n == t->n && ssid && !memcmp(ssid, t->b, n);
}

bool fp_same(const fp_name_t *a, const fp_name_t *b)
{
    return a->n == b->n && (!a->n || !memcmp(a->b, b->b, a->n));
}

/* The UTF-8 character at s (n bytes left): its length, 0 when it is none (a broken sequence, an
 * overlong form, a surrogate, past U+10FFFF), as chat_core.c reads text. */
static size_t utf8_len(const uint8_t *s, size_t n)
{
    unsigned c = s[0];
    if (c < 0x80) return 1;
    size_t len;
    unsigned cp;
    if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
    else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
    else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
    else return 0;
    if (len > n) return 0;
    for (size_t i = 1; i < len; ++i) {
        if ((s[i] & 0xC0) != 0x80) return 0;
        cp = cp << 6 | (s[i] & 0x3F);
    }
    if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return 0;
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    return len;
}

/* Appends k bytes at *o only when they fit whole with the NUL after them. */
static bool put(char *out, size_t cap, size_t *o, const char *p, size_t k)
{
    if (*o + k >= cap) return false;
    memcpy(out + *o, p, k);
    *o += k;
    return true;
}

size_t fp_json(char *out, size_t cap, const uint8_t *s, size_t n)
{
    static const char hx[] = "0123456789abcdef";
    size_t o = 0;
    if (!cap) return 0;
    out[0] = 0;
    for (size_t i = 0; s && i < n;) {
        unsigned c = s[i];
        char e[6];
        size_t el = 0, take = 1;
        const char *p = e;
        switch (c) {
        case '"': e[0] = '\\'; e[1] = '"'; el = 2; break;
        case '\\': e[0] = '\\'; e[1] = '\\'; el = 2; break;
        case '\n': e[0] = '\\'; e[1] = 'n'; el = 2; break;
        case '\r': e[0] = '\\'; e[1] = 'r'; el = 2; break;
        case '\t': e[0] = '\\'; e[1] = 't'; el = 2; break;
        case '\b': e[0] = '\\'; e[1] = 'b'; el = 2; break;
        case '\f': e[0] = '\\'; e[1] = 'f'; el = 2; break;
        default:
            if (c >= 0x20 && c < 0x7F) {
                e[0] = (char)c;
                el = 1;
            } else if (c >= 0x80 && (take = utf8_len(s + i, n - i)) > 0) {
                p = (const char *)s + i;                 /* UTF-8 as it is */
                el = take;
            } else {                                     /* a control byte, 0x7F, or a byte that is not UTF-8 */
                take = 1;
                e[0] = '\\'; e[1] = 'u'; e[2] = '0'; e[3] = '0'; e[4] = hx[c >> 4]; e[5] = hx[c & 15];
                el = 6;
            }
            break;
        }
        if (!put(out, cap, &o, p, el)) break;
        i += take;
    }
    out[o] = 0;
    return o;
}

size_t fp_text(char *out, size_t cap, const uint8_t *s, size_t n)
{
    size_t o = 0;
    if (!cap) return 0;
    out[0] = 0;
    for (size_t i = 0; s && i < n;) {
        unsigned c = s[i];
        size_t take = 1;
        if (c >= 0x20 && c < 0x7F) {
            if (!put(out, cap, &o, (const char *)s + i, 1)) break;
        } else if (c >= 0x80 && (take = utf8_len(s + i, n - i)) > 0) {
            if (!put(out, cap, &o, (const char *)s + i, take)) break;
        } else {
            take = 1;
            if (!put(out, cap, &o, "?", 1)) break;
        }
        i += take;
    }
    out[o] = 0;
    return o;
}

size_t fp_screen(char *out, size_t cap, const uint8_t *s, size_t n)
{
    size_t o = 0;
    if (!cap) return 0;
    out[0] = 0;
    for (size_t i = 0; s && i < n;) {
        unsigned c = s[i];
        size_t take = 1;
        char ch = (char)c;
        if (c < 0x20 || c >= 0x7F) {
            ch = '?';
            if (c >= 0x80) {
                take = utf8_len(s + i, n - i);
                if (!take) take = 1;                     /* a byte that is no character: one '?' of its own */
            }
        }
        if (!put(out, cap, &o, &ch, 1)) break;
        i += take;
    }
    out[o] = 0;
    return o;
}

/* FNV-1a over the length and the bytes, from basis h (two bases: two hashes, so a key is never a
 * chance match of another name's). */
static uint32_t fnv(uint32_t h, const fp_name_t *t)
{
    h = (h ^ t->n) * 16777619u;
    for (unsigned i = 0; i < t->n; i++) h = (h ^ t->b[i]) * 16777619u;
    return h;
}

void fp_key(const fp_name_t *t, char out[18])
{
    out[0] = 0;
    if (!t || !t->n) return;
    snprintf(out, 18, "P%08lX%08lX", (unsigned long)fnv(2166136261u, t), (unsigned long)fnv(0x5bd1e995u, t));
}

int fp_fmt_probe(char *out, size_t cap, const fp_name_t *t, const uint8_t sa[6], int rssi, unsigned ch)
{
    if (!cap) return 0;
    out[0] = 0;
    if (!t || !t->n || !sa) return 0;
    char ss[FP_JSON_MAX];
    fp_json(ss, sizeof ss, t->b, t->n);
    int n = snprintf(out, cap, "FOXPROBE {\"ssid\":\"%s\",\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"rssi\":%d,\"ch\":%u}\n", ss,
                     sa[0], sa[1], sa[2], sa[3], sa[4], sa[5], rssi, ch);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return 0;
    }
    return n;
}

int fp_fmt_fox(char *out, size_t cap, const fp_fox_t *f)
{
    if (!cap) return 0;
    out[0] = 0;
    if (!f) return 0;
    int n = snprintf(out, cap, "FOX {\"target\":\"%s\",\"rssi\":%d,\"ago\":%lu,\"tracking\":%s,\"buzzer\":%s,\"led\":%s,\"sweep\":\"%s\"",
                     f->target ? f->target : "", f->rssi, f->ago, f->tracking ? "true" : "false", f->buzzer ? "true" : "false",
                     f->led ? "true" : "false", f->sweep ? f->sweep : "");
    if (n < 0 || (size_t)n >= cap) {
        out[0] = 0;
        return 0;
    }
    size_t o = (size_t)n;
    if (f->probe && f->probe->n) {
        char ss[FP_JSON_MAX];
        fp_json(ss, sizeof ss, f->probe->b, f->probe->n);
        int k = snprintf(out + o, cap - o, ",\"probe\":\"%s\",\"pmac\":\"%s\",\"pago\":%ld", ss, f->pmac ? f->pmac : "",
                         f->pago < 0 ? -1L : f->pago);
        if (k < 0 || o + (size_t)k >= cap) {
            out[0] = 0;
            return 0;
        }
        o += (size_t)k;
    }
    if (o + 2 >= cap) {
        out[0] = 0;
        return 0;
    }
    out[o++] = '}';
    out[o++] = '\n';
    out[o] = 0;
    return (int)o;
}
