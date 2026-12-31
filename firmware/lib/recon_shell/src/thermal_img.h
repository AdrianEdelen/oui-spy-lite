#pragma once
/**
 * thermal_img.h - a Grove thermal camera's frame on its way to the phone: made into bytes and cut
 * into LINE THERMAL pieces on the C5 (sky-spy-c5's grove.cpp), put back together on the S3
 * (sensors.cpp), and written out as the app's SENSOR line with the picture in it.
 * Header-only, C and C++, nothing beyond the C library (test/host/grove_test.cpp runs it all).
 *
 * The picture is a byte a pixel from the frame's coldest pixel (0) to its hottest (255), so a
 * scene a few degrees wide still shows its detail. lo and hi are those two pixels' temperatures,
 * exactly; a viewer that wants a steadier picture than that maps them into a span of its own
 * (thermal_span_step and thermal_span_map below: the Recon's screen).
 *
 * The app's line (sensors.h), with the readings every SENSOR reading line has:
 *   {"s":"mlx90640","a":51,"tmax":34.80,"tmin":21.45,"tc":29.10,"amb":24.30,"cols":32,"rows":24,"px":"<base64>"}
 *   tmax, tmin  the hottest and the coldest pixel, C
 *   tc          the centre (its four middle pixels), C
 *   amb         the surroundings as the camera estimates them (left out when it has none), C
 *   cols, rows, px  the picture: cols * rows bytes, row by row from the top left, base64 ("w" and
 *               "h" would be read as other units' keys: "h" is humidity)
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "link_proto.h"

#define THERMAL_MAX_W   32
#define THERMAL_MAX_H   24
#define THERMAL_MAX_PX  (THERMAL_MAX_W * THERMAL_MAX_H)
/* The app's line at its longest: the readings, then 1024 base64 characters. */
#define THERMAL_LINE_MAX 1200

static inline const char *thermal_chip_name(uint8_t chip)
{
    switch (chip) {
    case LINK_THERMAL_MLX90640: return "mlx90640";
    case LINK_THERMAL_THERMAL2: return "thermal2";
    case LINK_THERMAL_AMG8833: return "amg8833";
    }
    return "thermal";
}

/* Degrees C as hundredths, rounded; NaN as INT16_MIN. */
static inline int16_t thermal_cc(float c)
{
    if (c != c) return INT16_MIN;
    float v = c * 100.0f;
    if (v < -32000.0f) v = -32000.0f;
    if (v > 32000.0f) v = 32000.0f;
    return (int16_t)lrintf(v);
}

/* ------------------------------------------------------------------ the C5: a frame into pieces */

/* A frame's temperatures (C, rows from the top left; NaN where a pixel has none) as bytes, and its
 * readings into hdr (w, h, lo, hi, ctr). amb is the caller's. */
static inline void thermal_quantize(const float *t, int w, int h, link_thermal_t *hdr, uint8_t *px)
{
    int n = w * h;
    float lo = 0, hi = 0;
    int any = 0;
    for (int i = 0; i < n; i++) {
        if (t[i] != t[i]) continue;
        if (!any || t[i] < lo) lo = t[i];
        if (!any || t[i] > hi) hi = t[i];
        any = 1;
    }
    float span = hi - lo;
    for (int i = 0; i < n; i++) {
        long v = (t[i] != t[i] || span <= 0) ? 0 : lrintf((t[i] - lo) * 255.0f / span);
        px[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    /* the centre: the four middle pixels (the one middle one of an odd side) */
    float sum = 0;
    int cnt = 0;
    for (int y = (h - 1) / 2; y <= h / 2; y++)
        for (int x = (w - 1) / 2; x <= w / 2; x++)
            if (t[y * w + x] == t[y * w + x]) sum += t[y * w + x], cnt++;
    hdr->w = (uint8_t)w;
    hdr->h = (uint8_t)h;
    hdr->lo = any ? thermal_cc(lo) : INT16_MIN;
    hdr->hi = any ? thermal_cc(hi) : INT16_MIN;
    hdr->ctr = cnt ? thermal_cc(sum / cnt) : INT16_MIN;
}

/* An MLX90640 measures its pixels in two halves, a chess board's (subpage (x + y) & 1), and a frame put
 * together after each half has the other half from one half earlier: where the scene moved, a comb
 * along its edges. M5Stack's own Thermal2 demo (SmoothDraw.ino) fills it in, and so does this, by the
 * same rule: a pixel of the older half whose four neighbours (all of the new half) moved a degree or
 * more on average takes their mean; one where little moved keeps its own; one with no value yet (NaN:
 * its half not read since the camera started) takes their mean too, so the first half read already
 * makes a whole picture. One difference, measured: M5 measures the movement against the picture it
 * drew last, fills and all, so a small hot spot (a pixel hotter than its neighbours) once filled
 * wrongly is filled wrongly again every other subpage for good, blinking between its own temperature
 * and theirs in a still scene. Here the movement is the camera's own readings, each against its last
 * (diff), and the fill goes into the frame sent (out, a copy of those readings), never back into them.
 * diff: by a pixel's place in its half ((y * w + x) / 2, w even); NaN where it has no last reading. */
static inline void thermal_chess_fill(float *out, const float *diff, int w, int h, int sub)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            if (((x + y) & 1) == sub) continue;     /* the new half's own */
            const int at = y * w + x;
            float moved = 0, sum = 0;
            int n = 0;
            if (x > 0) { moved += diff[(at - 1) >> 1]; sum += out[at - 1]; n++; }
            if (x < w - 1) { moved += diff[(at + 1) >> 1]; sum += out[at + 1]; n++; }
            if (y > 0) { moved += diff[(at - w) >> 1]; sum += out[at - w]; n++; }
            if (y < h - 1) { moved += diff[(at + w) >> 1]; sum += out[at + w]; n++; }
            if (out[at] == out[at] && !(moved >= (float)n)) continue;   /* its own, under a degree about it */
            if (!n || sum != sum) continue;
            out[at] = sum / (float)n;
        }
}

/* The picture the right way round. An MLX90640 looks out of its unit's face, and its pixels as they
 * come (row 0 at the top, column 0 at the left) are the scene mirrored left to right for a camera held
 * pointing away, as one is held (M5Stack's demos draw them as they come; the user saw the mirror).
 * mirror: left and right swapped (the default, THERMAL_ORIENT_DEFAULT); flip: top and bottom. The
 * Recon's own screen turned round (shell_set_flipped) turns the panel, picture and all. */
#define THERMAL_MIRROR 0x01u
#define THERMAL_FLIP   0x02u
#define THERMAL_ORIENT_DEFAULT THERMAL_MIRROR
static inline void thermal_orient(const uint8_t *in, uint8_t *out, int w, int h, unsigned orient)
{
    for (int y = 0; y < h; y++) {
        const uint8_t *r = in + (size_t)((orient & THERMAL_FLIP) ? h - 1 - y : y) * (size_t)w;
        uint8_t *o = out + (size_t)y * (size_t)w;
        if (orient & THERMAL_MIRROR)
            for (int x = 0; x < w; x++) o[x] = r[w - 1 - x];
        else memcpy(o, r, (size_t)w);
    }
}

/* Rows a piece carries: as many whole rows as fit one packet after the header. */
static inline int thermal_rows_per_piece(int w)
{
    int r = (LINK_PAYLOAD_MAX - (int)sizeof(link_thermal_t)) / (w > 0 ? w : 1);
    return r < 1 ? 1 : r;
}

static inline int thermal_pieces(int w, int h)
{
    int r = thermal_rows_per_piece(w);
    return (h + r - 1) / r;
}

/* Piece k of the frame (hdr's readings and seq, px) into out (LINK_PAYLOAD_MAX bytes): its length,
 * 0 past the last piece. */
static inline int thermal_piece(const link_thermal_t *hdr, const uint8_t *px, int k, uint8_t *out)
{
    int r = thermal_rows_per_piece(hdr->w), y0 = k * r;
    if (k < 0 || y0 >= hdr->h) return 0;
    int rows = hdr->h - y0 < r ? hdr->h - y0 : r;
    link_thermal_t p = *hdr;
    p.y0 = (uint8_t)y0;
    p.rows = (uint8_t)rows;
    p.flags = y0 + rows >= hdr->h ? LINK_THERMAL_LAST : 0;
    memcpy(out, &p, sizeof p);
    memcpy(out + sizeof p, px + y0 * hdr->w, (size_t)(rows * hdr->w));
    return (int)sizeof p + rows * hdr->w;
}

/* ------------------------------------------------------------------ colour */

/* A pixel byte's colour on the heat palette, cold to hot: indigo, violet, hot pink, orange, yellow,
 * near white. Flat neon stops, no grey; the app's thermal view uses the same stops (grove_units.dart). */
static const uint8_t k_thermal_stops[6][4] = {
    { 0, 12, 6, 48 }, { 64, 96, 16, 200 }, { 128, 255, 32, 140 }, { 192, 255, 150, 20 }, { 232, 255, 230, 60 }, { 255, 255, 255, 230 },
};

static inline void thermal_color(uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    int k = 0;
    while (k < 4 && v > k_thermal_stops[k + 1][0]) k++;
    const uint8_t *a = k_thermal_stops[k], *z = k_thermal_stops[k + 1];
    int span = z[0] - a[0], f = v - a[0];
    *r = (uint8_t)(a[1] + (z[1] - a[1]) * f / span);
    *g = (uint8_t)(a[2] + (z[2] - a[2]) * f / span);
    *b = (uint8_t)(a[3] + (z[3] - a[3]) * f / span);
}

/* ------------------------------------------------------------------ the S3: pieces into a frame */

typedef struct {
    link_thermal_t wh;            /* the frame coming in */
    uint32_t wrows;               /* its rows in so far, a bit each */
    uint8_t wpx[THERMAL_MAX_PX];
    link_thermal_t h;             /* the last whole frame (y0 0, rows h) */
    uint8_t px[THERMAL_MAX_PX];
    uint32_t n;                   /* whole frames put together */
    uint32_t lost;                /* frames given up: a piece of them went missing */
    uint8_t orient;               /* THERMAL_MIRROR, THERMAL_FLIP: how a whole frame is turned into px */
} thermal_asm_t;

/* A LINE THERMAL piece in. 1: it finished a frame, now in a->h and a->px (turned as a->orient says);
 * 0: not yet (or the frame it belongs to lost a piece and is given up); -1: not a piece. */
static inline int thermal_asm_put(thermal_asm_t *a, const uint8_t *b, int len)
{
    link_thermal_t p;
    if (len < (int)sizeof p) return -1;
    memcpy(&p, b, sizeof p);
    if (!p.w || !p.h || p.w > THERMAL_MAX_W || p.h > THERMAL_MAX_H || !p.rows || p.y0 + p.rows > p.h) return -1;
    if (len != (int)sizeof p + p.rows * p.w) return -1;
    if (p.seq != a->wh.seq || p.w != a->wh.w || p.h != a->wh.h || p.addr != a->wh.addr || p.chip != a->wh.chip) {
        if (a->wrows) a->lost++;              /* the last one never finished */
        a->wh = p;
        a->wrows = 0;
    }
    memcpy(a->wpx + p.y0 * p.w, b + sizeof p, (size_t)(p.rows * p.w));
    for (int r = 0; r < p.rows; r++) a->wrows |= 1u << (p.y0 + r);
    if (!(p.flags & LINK_THERMAL_LAST)) return 0;
    uint32_t all = p.h >= 32 ? 0xFFFFFFFFu : (1u << p.h) - 1u;
    uint32_t got = a->wrows;
    a->wrows = 0;
    a->wh.seq = (uint8_t)(p.seq + 0x80);       /* a stray copy of this frame's pieces starts a new one */
    if (got != all) {
        a->lost++;
        return 0;
    }
    a->h = p;                                  /* the last piece's readings: the frame's, like every piece's */
    a->h.y0 = 0;
    a->h.rows = p.h;
    a->h.flags = LINK_THERMAL_LAST;
    thermal_orient(a->wpx, a->px, p.w, p.h, a->orient);
    a->n++;
    return 1;
}

/* n bytes as base64 into out (cap with its NUL): the characters written, -1 if they do not fit. */
static inline int thermal_b64(const uint8_t *in, int n, char *out, int cap)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    int need = (n + 2) / 3 * 4;
    if (need + 1 > cap) return -1;
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = k[v >> 18 & 63];
        out[o++] = k[v >> 12 & 63];
        out[o++] = i + 1 < n ? k[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? k[v & 63] : '=';
    }
    out[o] = 0;
    return o;
}

/* Hundredths of a degree as a JSON number ("-3.05", "21.40"). */
static inline int thermal_num(char *out, int cap, int16_t cc)
{
    int v = cc < 0 ? -cc : cc;
    return snprintf(out, (size_t)cap, "%s%d.%02d", cc < 0 ? "-" : "", v / 100, v % 100);
}

/* The frame as a SENSOR reading line's JSON (no "SENSOR " in front, no newline): its readings, and
 * with px its picture too. The length, or 0 when it does not fit cap (cap counts the NUL). */
static inline int thermal_json(const link_thermal_t *h, const uint8_t *px, char *out, int cap)
{
    char lo[12], hi[12], tc[12], amb[12];
    thermal_num(lo, sizeof lo, h->lo);
    thermal_num(hi, sizeof hi, h->hi);
    thermal_num(tc, sizeof tc, h->ctr);
    thermal_num(amb, sizeof amb, h->amb);
    int o = snprintf(out, (size_t)cap, "{\"s\":\"%s\",\"a\":%u", thermal_chip_name(h->chip), (unsigned)h->addr);
    if (o <= 0 || o >= cap) return 0;
    if (h->lo != INT16_MIN && h->hi != INT16_MIN) o += snprintf(out + o, (size_t)(cap - o), ",\"tmax\":%s,\"tmin\":%s", hi, lo);
    if (o >= cap) return 0;
    if (h->ctr != INT16_MIN) o += snprintf(out + o, (size_t)(cap - o), ",\"tc\":%s", tc);
    if (o >= cap) return 0;
    if (h->amb != INT16_MIN) o += snprintf(out + o, (size_t)(cap - o), ",\"amb\":%s", amb);
    if (o >= cap) return 0;
    if (px) {
        o += snprintf(out + o, (size_t)(cap - o), ",\"cols\":%u,\"rows\":%u,\"px\":\"", (unsigned)h->w, (unsigned)h->h);
        if (o >= cap) return 0;
        int m = thermal_b64(px, h->w * h->h, out + o, cap - o);
        if (m < 0) return 0;
        o += m;
        if (o + 2 >= cap) return 0;
        out[o++] = '"';
    }
    if (o + 1 >= cap) return 0;
    out[o++] = '}';
    out[o] = 0;
    return o;
}

/* ------------------------------------------------------------------ the S3's screen: a steady picture */
/* The C5 stretches every frame from its own coldest pixel to its hottest, and with a frame each
 * subpage (16 a second) a new hottest or coldest pixel would shift every colour from one frame to the
 * next, and a scene of one temperature would show its noise in every colour. The screen colours
 * by a span of its own instead (hundredths of a degree C): out at once half way to a hotter hottest
 * or a colder coldest, back in a tenth of the way a frame (four fifths of the way in a second at 16
 * a second), never narrower than THERMAL_SPAN_MIN. The read-outs and the marks stay the frame's own. */
#define THERMAL_SPAN_MIN 200    /* 2 C */
typedef struct {
    float lo, hi;
    int on;                     /* 0: none yet (the next frame's own span) */
} thermal_span_t;

/* A frame's coldest and hottest (INT16_MIN: none, the span left as it is) into the span; snap: to
 * the frame's own at once (a first frame, a new camera, after a pause). */
static inline void thermal_span_step(thermal_span_t *s, int16_t lo, int16_t hi, int snap)
{
    if (lo == INT16_MIN || hi == INT16_MIN || hi < lo) return;
    if (snap || !s->on) {
        s->lo = (float)lo;
        s->hi = (float)hi;
        s->on = 1;
    } else {
        s->lo += ((float)lo - s->lo) * ((float)lo < s->lo ? 0.5f : 0.1f);
        s->hi += ((float)hi - s->hi) * ((float)hi > s->hi ? 0.5f : 0.1f);
    }
    if (s->hi - s->lo < (float)THERMAL_SPAN_MIN) {
        float m = (s->hi + s->lo) / 2;
        s->lo = m - THERMAL_SPAN_MIN / 2.0f;
        s->hi = m + THERMAL_SPAN_MIN / 2.0f;
    }
}

/* Each pixel byte of a frame (0 at lo, 255 at hi) to its place in the span, 0-255 (past either end:
 * the end): out[v], what a 256-colour palette is looked up with. With no span, or a frame without
 * temperatures, each byte as it is. */
static inline void thermal_span_map(const thermal_span_t *s, int16_t lo, int16_t hi, uint8_t out[256])
{
    int ok = s->on && lo != INT16_MIN && hi != INT16_MIN && hi >= lo && s->hi > s->lo;
    float k = ok ? (float)(hi - lo) / 255.0f : 0.0f, d = ok ? s->hi - s->lo : 1.0f;
    for (int v = 0; v < 256; v++) {
        if (!ok) {
            out[v] = (uint8_t)v;
            continue;
        }
        long i = lrintf(((float)lo + k * (float)v - s->lo) * 255.0f / d);
        out[v] = (uint8_t)(i < 0 ? 0 : i > 255 ? 255 : i);
    }
}
