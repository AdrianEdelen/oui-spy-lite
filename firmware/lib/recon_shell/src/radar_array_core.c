/* radar_array_core.c - radar arrays: the arrays kept, their lines, rotation and merge (radar_array_core.h). */
#include "radar_array_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void ra_rotate(float deg, float x, float y, float *ax, float *ay)
{
    const double f = (double)deg * M_PI / 180.0, c = cos(f), s = sin(f);
    *ax = (float)(x * c + y * s);
    *ay = (float)(y * c - x * s);
}

int ra_merge(const ra_pt_t *pts, int n, float gate_m, uint32_t gate_ms, ra_dot_t *out, int cap)
{
    if (n > RA_PTS) n = RA_PTS;
    if (n <= 0 || cap <= 0) return 0;
    int parent[RA_PTS], cnt[RA_PTS];
    double sx[RA_PTS], sy[RA_PTS];
    uint16_t mask[RA_PTS];
    for (int i = 0; i < n; i++) {
        parent[i] = i;
        cnt[i] = 1;
        sx[i] = pts[i].x;
        sy[i] = pts[i].y;
        mask[i] = (uint16_t)(1u << (pts[i].radar % 16));
    }
    /* the pairs two radars placed near in time and place, nearest first */
    static const int kPairs = RA_PTS * (RA_PTS - 1) / 2;
    struct { float d2; uint8_t i, j; } pr[RA_PTS * (RA_PTS - 1) / 2];
    int np = 0;
    const float g2 = gate_m * gate_m;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n && np < kPairs; j++) {
            if (pts[i].radar == pts[j].radar) continue;
            uint32_t dt = pts[i].at > pts[j].at ? pts[i].at - pts[j].at : pts[j].at - pts[i].at;
            if (dt > gate_ms) continue;
            float dx = pts[i].x - pts[j].x, dy = pts[i].y - pts[j].y, d2 = dx * dx + dy * dy;
            if (!(d2 <= g2)) continue;   /* (a NAN never merges) */
            int k = np++;
            while (k > 0 && pr[k - 1].d2 > d2) {   /* insertion: equal ones keep their order */
                pr[k] = pr[k - 1];
                k--;
            }
            pr[k].d2 = d2;
            pr[k].i = (uint8_t)i;
            pr[k].j = (uint8_t)j;
        }
    for (int k = 0; k < np; k++) {
        int a = pr[k].i, b = pr[k].j;
        while (parent[a] != a) a = parent[a];
        while (parent[b] != b) b = parent[b];
        if (a == b || (mask[a] & mask[b])) continue;   /* one dot, never two of one radar's people in one */
        /* the two dots' middles near too: never a chain of placings run together */
        double dx = sx[a] / cnt[a] - sx[b] / cnt[b], dy = sy[a] / cnt[a] - sy[b] / cnt[b];
        if (dx * dx + dy * dy > (double)g2) continue;
        if (b < a) {
            int t = a;
            a = b;
            b = t;
        }
        parent[b] = a;
        cnt[a] += cnt[b];
        sx[a] += sx[b];
        sy[a] += sy[b];
        mask[a] |= mask[b];
    }
    int m = 0;
    for (int i = 0; i < n && m < cap; i++) {
        if (parent[i] != i) continue;
        out[m].x = (float)(sx[i] / cnt[i]);
        out[m].y = (float)(sy[i] / cnt[i]);
        out[m].radars = mask[i];
        out[m].n = (uint8_t)cnt[i];
        m++;
    }
    return m;
}

/* ---------------------------------------------------------------- the arrays kept */
static ra_array_t s_arr[RA_ARRAYS];
static int s_n;
static uint32_t s_gen = 1;

int ra_count(void) { return s_n; }
const ra_array_t *ra_at(int i) { return i >= 0 && i < s_n ? &s_arr[i] : NULL; }
uint32_t ra_gen(void) { return s_gen; }

static int same(const ra_array_t *a, const ra_array_t *b)
{
    if (strcmp(a->name, b->name) || a->n != b->n) return 0;
    for (int i = 0; i < a->n; i++)
        if (memcmp(a->r[i].id, b->r[i].id, 3) || a->r[i].facing != b->r[i].facing) return 0;
    return 1;
}

static int name_ok(const char *s)
{
    size_t n = strlen(s);
    if (!n || n >= RA_NAME || s[0] == ' ' || s[n - 1] == ' ') return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7E || c == '"' || c == '\\') return 0;
    }
    return 1;
}

static int fits(const ra_array_t *a)
{
    if (!name_ok(a->name) || a->n < 1 || a->n > RA_RADARS) return 0;
    for (int i = 0; i < a->n; i++) {
        if (a->r[i].facing < 0 || a->r[i].facing > 359) return 0;
        for (int j = 0; j < i; j++)
            if (!memcmp(a->r[i].id, a->r[j].id, 3)) return 0;
    }
    return 1;
}

int ra_set(int slot, const ra_array_t *a)
{
    if (slot < 0 || slot > s_n || slot >= RA_ARRAYS || !a || !fits(a)) return -1;
    if (slot < s_n && same(&s_arr[slot], a)) return 0;
    ra_array_t t;
    memset(&t, 0, sizeof t);
    memcpy(t.name, a->name, sizeof t.name);
    t.name[RA_NAME - 1] = 0;
    t.n = a->n;
    memcpy(t.r, a->r, sizeof t.r[0] * a->n);
    s_arr[slot] = t;
    if (slot == s_n) s_n++;
    s_gen++;
    return 1;
}

int ra_del(int slot)
{
    if (slot < 0 || slot >= s_n) return 0;
    memmove(&s_arr[slot], &s_arr[slot + 1], sizeof s_arr[0] * (size_t)(s_n - slot - 1));
    s_n--;
    memset(&s_arr[s_n], 0, sizeof s_arr[0]);
    s_gen++;
    return 1;
}

void ra_clear(void)
{
    if (!s_n) return;
    memset(s_arr, 0, sizeof s_arr);
    s_n = 0;
    s_gen++;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int ra_parse(const char *line, ra_array_t *out)
{
    if (!line || !out) return 0;
    ra_array_t a;
    memset(&a, 0, sizeof a);
    const char *p = line;
    while (*p == ' ') p++;
    for (;;) {
        if (a.n >= RA_RADARS) return 0;
        uint8_t id[3];
        for (int k = 0; k < 3; k++) {
            int h = hexv(p[0]), l = h < 0 ? -1 : hexv(p[1]);
            if (h < 0 || l < 0) return 0;
            id[k] = (uint8_t)(h << 4 | l);
            p += 2;
        }
        if (*p++ != ':') return 0;
        int deg = 0, digits = 0;
        while (*p >= '0' && *p <= '9' && digits < 4) deg = deg * 10 + (*p++ - '0'), digits++;
        if (!digits || deg > 359) return 0;
        memcpy(a.r[a.n].id, id, 3);
        a.r[a.n].facing = (int16_t)deg;
        a.n++;
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != ' ') return 0;
        break;
    }
    while (*p == ' ') p++;
    size_t len = strlen(p);
    while (len && p[len - 1] == ' ') len--;
    if (!len || len >= RA_NAME) return 0;
    memcpy(a.name, p, len);
    a.name[len] = 0;
    if (!fits(&a)) return 0;
    *out = a;
    return 1;
}

size_t ra_line(const ra_array_t *a, char *out, size_t cap)
{
    if (!cap) return 0;
    size_t w = 0;
    out[0] = 0;
    for (int i = 0; i < a->n && w < cap; i++)
        w += (size_t)snprintf(out + w, cap - w, "%s%02X%02X%02X:%d", i ? "," : "", a->r[i].id[0], a->r[i].id[1], a->r[i].id[2],
                              a->r[i].facing);
    if (w < cap) w += (size_t)snprintf(out + w, cap - w, " %s", a->name);
    return w < cap ? w : cap - 1;
}

#define RA_PACK_V 1

size_t ra_pack(uint8_t *buf, size_t cap)
{
    size_t w = 0;
    if (cap < 2) return 0;
    buf[w++] = RA_PACK_V;
    buf[w++] = (uint8_t)s_n;
    for (int i = 0; i < s_n; i++) {
        const ra_array_t *a = &s_arr[i];
        size_t nl = strlen(a->name);
        if (w + 1 + nl + 1 + (size_t)a->n * 5 > cap) return 0;
        buf[w++] = (uint8_t)nl;
        memcpy(buf + w, a->name, nl);
        w += nl;
        buf[w++] = a->n;
        for (int k = 0; k < a->n; k++) {
            memcpy(buf + w, a->r[k].id, 3);
            buf[w + 3] = (uint8_t)(a->r[k].facing & 0xFF);
            buf[w + 4] = (uint8_t)((uint16_t)a->r[k].facing >> 8);
            w += 5;
        }
    }
    return w;
}

int ra_unpack(const uint8_t *buf, size_t len)
{
    if (!buf || len < 2 || buf[0] != RA_PACK_V || buf[1] > RA_ARRAYS) return 0;
    ra_array_t arr[RA_ARRAYS];
    memset(arr, 0, sizeof arr);
    size_t r = 2;
    int n = buf[1];
    for (int i = 0; i < n; i++) {
        ra_array_t *a = &arr[i];
        if (r >= len) return 0;
        size_t nl = buf[r++];
        if (nl >= RA_NAME || r + nl + 1 > len) return 0;
        memcpy(a->name, buf + r, nl);
        r += nl;
        a->n = buf[r++];
        if (a->n > RA_RADARS || r + (size_t)a->n * 5 > len) return 0;
        for (int k = 0; k < a->n; k++) {
            memcpy(a->r[k].id, buf + r, 3);
            a->r[k].facing = (int16_t)(buf[r + 3] | buf[r + 4] << 8);
            r += 5;
        }
        if (!fits(a)) return 0;
    }
    if (r != len) return 0;
    memcpy(s_arr, arr, sizeof s_arr);
    s_n = n;
    s_gen++;
    return 1;
}
