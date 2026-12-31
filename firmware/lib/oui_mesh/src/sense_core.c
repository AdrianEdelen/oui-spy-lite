/*
 * sense_core.c - a mesh sensor's readings on the mesh (sense_core.h).
 */
#include "sense_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The keys the line sets itself: a sensor's text may not set them again. */
static int reserved_key(const char *k, size_t n)
{
    static const char *const keys[] = {"node", "seq", "ev"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (strlen(keys[i]) == n && !memcmp(keys[i], k, n)) return 1;
    return 0;
}

int sense_text_ok(const char *t, size_t n)
{
    if (!t || n < 2 || n > SENSE_TEXT_MAX) return 0;
    char stack[8];
    int depth = 0;
    size_t i = 0;
    while (i < n && t[i] == ' ') i++;
    if (i >= n || t[i] != '"') return 0;   /* members: a key first */
    while (i < n) {
        unsigned char c = (unsigned char)t[i];
        if (c < 0x20 || c > 0x7e || c == '\\') return 0;
        if (c == '"') {
            size_t s = ++i;
            while (i < n && t[i] != '"') {
                unsigned char d = (unsigned char)t[i];
                if (d < 0x20 || d > 0x7e || d == '\\') return 0;
                i++;
            }
            if (i >= n) return 0;   /* a quote left open */
            size_t e = i++;
            size_t j = i;
            while (j < n && t[j] == ' ') j++;
            if (j < n && t[j] == ':' && reserved_key(t + s, e - s)) return 0;
            continue;
        }
        if (c == '[' || c == '{') {
            if (depth >= (int)sizeof stack) return 0;
            stack[depth++] = (char)c;
        } else if (c == ']' || c == '}') {
            if (!depth || stack[depth - 1] != (c == ']' ? '[' : '{')) return 0;
            depth--;
        }
        i++;
    }
    if (depth) return 0;
    size_t e = n;
    while (e && t[e - 1] == ' ') e--;
    return e && t[e - 1] != ',' && t[e - 1] != ':';
}

void sense_mac(char out[18], const uint8_t id[3])
{
    snprintf(out, 18, "02:53:4E:%02X:%02X:%02X", id[0], id[1], id[2]);
}

size_t sense_pack(uint8_t *out, size_t cap, const uint8_t id[3], uint16_t seq, uint8_t flags,
                  const char *text, size_t n)
{
    if (!out || !id || !sense_text_ok(text, n) || cap < SENSE_HDR + n) return 0;
    memcpy(out, id, 3);
    out[3] = SENSE_VER;
    out[4] = (uint8_t)(seq & 0xff);
    out[5] = (uint8_t)(seq >> 8);
    out[6] = flags;
    memcpy(out + SENSE_HDR, text, n);
    return SENSE_HDR + n;
}

int sense_line(char *out, size_t cap, const uint8_t *b, size_t len)
{
    if (!out || !cap) return -1;
    out[0] = 0;
    if (!b || len < SENSE_HDR + 2 || b[3] != SENSE_VER) return -1;
    size_t n = len - SENSE_HDR;
    while (n && b[SENSE_HDR + n - 1] == 0) n--;   /* a pad after the text */
    const char *t = (const char *)b + SENSE_HDR;
    if (!sense_text_ok(t, n)) return -1;
    unsigned seq = (unsigned)(b[4] | (b[5] << 8));
    int w = snprintf(out, cap, "SENSE {\"node\":\"%02X%02X%02X\",\"seq\":%u,\"ev\":%u,", b[0], b[1], b[2], seq,
                     (unsigned)(b[6] & SENSE_EV));
    if (w < 0 || (size_t)w + n + 2 > cap) {
        out[0] = 0;
        return -1;
    }
    memcpy(out + w, t, n);
    w += (int)n;
    out[w++] = '}';
    out[w] = 0;
    return w;
}

/* ------------------------------------------------------------------ TRACK frames */
/* v * k rounded, held to lo..hi; 0 when v is no number. */
static int held(float v, float k, int lo, int hi)
{
    if (!isfinite(v)) return 0;
    double x = (double)v * (double)k;
    if (x < (double)lo) return lo;
    if (x > (double)hi) return hi;
    return (int)lround(x);
}

static void put16(uint8_t *p, int v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
}

static int s16(const uint8_t *p) { return (int16_t)(uint16_t)(p[0] | p[1] << 8); }

size_t sense_track_pack(uint8_t *out, size_t cap, const sense_track_t *t)
{
    if (!out || !t) return 0;
    int ntg = t->pres <= 0 || t->ntg < 0 ? 0 : t->ntg > SENSE_TRACK_TG ? SENSE_TRACK_TG : t->ntg;
    size_t len = SENSE_TRACK_HDR + 5u * (size_t)ntg;
    if (cap < len) return 0;
    int dist = t->pres > 0 && isfinite(t->dist) && t->dist >= 0;
    memcpy(out, t->id, 3);
    out[3] = SENSE_TRACK_VER;
    put16(out + 4, t->seq);
    out[6] = (uint8_t)((t->pres > 0 ? SENSE_TRACK_PRES : 0) | (dist ? SENSE_TRACK_DIST : 0) | (ntg << 2));
    out[7] = (uint8_t)(t->pres <= 0 || t->n < 0 ? 0 : t->n > 255 ? 255 : t->n);
    put16(out + 8, dist ? held(t->dist, 100.0f, 0, 65535) : 0);
    for (int i = 0; i < ntg; i++) {
        uint8_t *p = out + SENSE_TRACK_HDR + 5 * i;
        put16(p, held(t->tg[i][0], 100.0f, -32767, 32767));
        put16(p + 2, held(t->tg[i][1], 100.0f, -32767, 32767));
        p[4] = (uint8_t)(int8_t)held(t->tg[i][2], 1.0f / SENSE_DOP_MS, -127, 127);
    }
    return len;
}

int sense_track_unpack(const uint8_t *b, size_t len, sense_track_t *t)
{
    if (!b || !t || len < SENSE_TRACK_HDR || b[3] != SENSE_TRACK_VER) return 0;
    int ntg = (b[6] >> 2) & 3;
    if (len < SENSE_TRACK_HDR + 5u * (size_t)ntg) return 0;
    memset(t, 0, sizeof *t);
    memcpy(t->id, b, 3);
    t->seq = (uint16_t)(b[4] | b[5] << 8);
    t->pres = (int8_t)(b[6] & SENSE_TRACK_PRES ? 1 : 0);
    t->dist = (b[6] & SENSE_TRACK_DIST) ? (float)(b[8] | b[9] << 8) / 100.0f : NAN;
    t->n = b[7];
    t->ntg = ntg;
    for (int i = 0; i < ntg; i++) {
        const uint8_t *p = b + SENSE_TRACK_HDR + 5 * i;
        t->tg[i][0] = (float)s16(p) / 100.0f;
        t->tg[i][1] = (float)s16(p + 2) / 100.0f;
        t->tg[i][2] = (float)(int8_t)p[4] * SENSE_DOP_MS;
    }
    return 1;
}

int sense_track_line(char *out, size_t cap, const uint8_t *b, size_t len)
{
    if (!out || !cap) return -1;
    out[0] = 0;
    sense_track_t t;
    if (!sense_track_unpack(b, len, &t)) return -1;
    size_t w = 0;
#define TPUT(...)                                                           \
    do {                                                                    \
        int k = snprintf(out + w, cap - w, __VA_ARGS__);                    \
        if (k < 0 || (size_t)k >= cap - w) { out[0] = 0; return -1; }      \
        w += (size_t)k;                                                     \
    } while (0)
    TPUT("TRACK {\"node\":\"%02X%02X%02X\",\"seq\":%u,\"pres\":%d,\"n\":%d", t.id[0], t.id[1], t.id[2], (unsigned)t.seq,
         t.pres > 0 ? 1 : 0, t.n);
    if (!isnan(t.dist)) TPUT(",\"dist\":%.2f", (double)t.dist);
    if (t.ntg) {
        TPUT(",\"tg\":[");
        for (int i = 0; i < t.ntg; i++)
            TPUT("%s[%.2f,%.2f,%.2f]", i ? "," : "", (double)t.tg[i][0], (double)t.tg[i][1], (double)t.tg[i][2]);
        TPUT("]");
    }
    TPUT("}");
#undef TPUT
    return (int)w;
}

/* The next word of s (spaces skipped): its start, its length in *n. */
static const char *word(const char *s, size_t *n)
{
    while (*s == ' ') s++;
    size_t i = 0;
    while (s[i] && s[i] != ' ') i++;
    *n = i;
    return s;
}

/* The whole of w (n chars) as a finite number. */
static int number(const char *w, size_t n, double *out)
{
    char b[32];
    if (!n || n >= sizeof b) return 0;
    memcpy(b, w, n);
    b[n] = 0;
    char *e;
    double d = strtod(b, &e);
    if (e != b + n || !isfinite(d)) return 0;
    *out = d;
    return 1;
}

static int dash(const char *w, size_t n) { return n == 1 && w[0] == '-'; }

static float facing(double d)
{
    d = fmod(d, 360.0);
    if (d < 0) d += 360.0;
    return (float)d;
}

int sense_place_verb(const char *line, uint8_t *state, double *lat, double *lon, float *aim)
{
    if (!line || !state || !lat || !lon || !aim) return -1;
    size_t vn, n1, n2, n3, n4;
    const char *v = word(line, &vn);
    int place = vn == 5 && !memcmp(v, "place", 5), aimv = vn == 3 && !memcmp(v, "aim", 3);
    if (!place && !aimv) return 0;
    const char *a = word(v + vn, &n1), *b = word(a + n1, &n2), *c = word(b + n2, &n3);
    (void)word(c + n3, &n4);   /* a fourth word: too many */
    if (aimv) {
        double x;
        if (!n1 || n2) return -1;
        if (dash(a, n1)) {
            *aim = NAN;
            return 1;
        }
        if (!number(a, n1, &x)) return -1;
        *aim = facing(x);
        return 1;
    }
    if (dash(a, n1) && !n2) {   /* off the map */
        *state = SENSE_PLACE_OFF;
        *aim = NAN;
        return 1;
    }
    double la, lo, x = 0;
    if (!number(a, n1, &la) || !number(b, n2, &lo) || n4) return -1;
    if (la < -90 || la > 90 || lo < -180 || lo > 180 || (la == 0 && lo == 0)) return -1;
    int has_aim = n3 > 0, no_aim = dash(c, n3);
    if (has_aim && !no_aim && !number(c, n3, &x)) return -1;
    *state = SENSE_PLACE_SET;
    *lat = la;
    *lon = lo;
    if (no_aim) *aim = NAN;
    else if (has_aim) *aim = facing(x);
    return 1;
}

size_t sense_cfg_text(char *out, size_t cap, const char *kind, int pres, uint8_t state, double lat, double lon,
                      float aim, int fov, float rng, float vr, const char *extra)
{
    char t[SENSE_TEXT_MAX + 1];
    size_t w = 0;
#define CFG_PUT(...)                                                        \
    do {                                                                    \
        int k = snprintf(t + w, sizeof t - w, __VA_ARGS__);                 \
        if (k < 0 || (size_t)k >= sizeof t - w) return 0;                   \
        w += (size_t)k;                                                     \
    } while (0)
    CFG_PUT("\"kind\":\"%s\",\"cfg\":1", kind ? kind : "");
    if (pres >= 0) CFG_PUT(",\"pres\":%d", pres ? 1 : 0);
    if (state == SENSE_PLACE_SET && isfinite(lat) && isfinite(lon)) {
        CFG_PUT(",\"at\":[%.7f,%.7f]", lat, lon);
        if (isfinite(aim)) CFG_PUT(",\"aim\":%.1f", (double)aim);
    } else if (state == SENSE_PLACE_OFF) {
        CFG_PUT(",\"at\":[]");
    }
    CFG_PUT(",\"fov\":%d,\"rng\":%.1f,\"vr\":%.1f", fov, (double)rng, (double)vr);
    if (extra && extra[0]) CFG_PUT(",%s", extra);
#undef CFG_PUT
    if (!sense_text_ok(t, w) || w + 1 > cap) return 0;
    memcpy(out, t, w + 1);
    return w;
}
