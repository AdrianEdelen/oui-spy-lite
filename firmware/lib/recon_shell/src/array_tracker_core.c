/*
 * array_tracker_core.c - a radar array as the motion tracker, round (array_tracker_core.h).
 *
 * Every shape by its coverage of each pixel (anti-aliased, no glow), over just the pixels near it.
 */
#include "array_tracker_core.h"

#include <math.h>
#include <string.h>

/* the tracker's colours (tracker_core.c) */
static const uint8_t k_navy[3] = { 0, 25, 89 };
static const uint8_t k_line[3] = { 85, 178, 253 };
static const uint8_t k_bar[3] = { 53, 134, 255 };
static const uint8_t k_coral[3] = { 242, 131, 122 };
static const uint8_t k_field[3] = { 192, 218, 253 };
static const uint8_t k_wave[3] = { 174, 217, 231 };
static const uint8_t k_blob[3] = { 229, 232, 238 };
#define WAVE_A 0.5f
#define DEG 0.017453293f

static inline uint16_t pack(int r, int g, int b)
{
    uint16_t c = (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
    return (uint16_t)((c >> 8) | (c << 8));
}

static inline void unpack(uint16_t p, int *r, int *g, int *b)
{
    uint16_t c = (uint16_t)((p >> 8) | (p << 8));
    int r5 = c >> 11, g6 = (c >> 5) & 0x3f, b5 = c & 0x1f;
    *r = (r5 << 3) | (r5 >> 2);
    *g = (g6 << 2) | (g6 >> 4);
    *b = (b5 << 3) | (b5 >> 2);
}

static inline uint16_t over(uint16_t p, const uint8_t c[3], float a)
{
    if (a <= 0.0f) return p;
    if (a >= 1.0f) return pack(c[0], c[1], c[2]);
    int r, g, b;
    unpack(p, &r, &g, &b);
    return pack((int)(r + (c[0] - r) * a + 0.5f), (int)(g + (c[1] - g) * a + 0.5f), (int)(b + (c[2] - b) * a + 0.5f));
}

static inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

uint16_t at_colour(int which)
{
    const uint8_t *c = which == AT_LINE ? k_line : which == AT_BAR ? k_bar : which == AT_CORAL ? k_coral : which == AT_FIELD ? k_field : k_navy;
    return pack(c[0], c[1], c[2]);
}

/* ------------------------------------------------------------------- the line art, into a coverage map */
typedef struct {
    uint8_t *cov;
    int w, h;
} cv_t;

static inline void ink(cv_t *c, int x, int y, float a)
{
    if (a <= 0.0f || x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    int v = (int)(a * 255.0f + 0.5f);
    uint8_t *p = &c->cov[y * c->w + x];
    if (v > *p) *p = (uint8_t)(v > 255 ? 255 : v);
}

/* An arc of radius r about (cx, cy), from a0 to a1 degrees clockwise from up (a1 - a0 >= 360: the whole
 * ring), stroke wide, square ends. */
static void arc(cv_t *c, float cx, float cy, float r, float a0, float a1, float stroke)
{
    float hw = stroke * 0.5f, rout = r + hw + 1.0f;
    int whole = a1 - a0 >= 360.0f;
    int ya = (int)floorf(cy - rout), yb = (int)ceilf(cy + rout), xa = (int)floorf(cx - rout), xb = (int)ceilf(cx + rout);
    if (ya < 0) ya = 0;
    if (xa < 0) xa = 0;
    if (yb > c->h - 1) yb = c->h - 1;
    if (xb > c->w - 1) xb = c->w - 1;
    float span = a1 - a0;
    for (int y = ya; y <= yb; y++) {
        float dy = (float)y + 0.5f - cy;
        for (int x = xa; x <= xb; x++) {
            float dx = (float)x + 0.5f - cx, d = sqrtf(dx * dx + dy * dy);
            float rc = clamp01(hw + 0.5f - fabsf(d - r));
            if (rc <= 0) continue;
            if (!whole) {
                float ang = atan2f(dx, -dy) / DEG - a0;
                while (ang < -180.0f) ang += 360.0f;
                while (ang >= 180.0f + span) ang -= 360.0f;
                /* square ends: the arc's length past each end, in pixels */
                float in0 = ang * DEG * r, in1 = (span - ang) * DEG * r;
                rc *= clamp01(0.5f + in0) * clamp01(0.5f + in1);
            }
            ink(c, x, y, rc);
        }
    }
}

/* A straight line from (x0, y0) to (x1, y1), square ends. */
static void seg(cv_t *c, float ax, float ay, float bx, float by, float stroke)
{
    float hw = stroke * 0.5f, vx = bx - ax, vy = by - ay, len = sqrtf(vx * vx + vy * vy);
    if (len <= 0) return;
    float ux = vx / len, uy = vy / len;
    int xa = (int)floorf(fminf(ax, bx) - hw - 1), xb = (int)ceilf(fmaxf(ax, bx) + hw + 1);
    int ya = (int)floorf(fminf(ay, by) - hw - 1), yb = (int)ceilf(fmaxf(ay, by) + hw + 1);
    if (xa < 0) xa = 0;
    if (ya < 0) ya = 0;
    if (xb > c->w - 1) xb = c->w - 1;
    if (yb > c->h - 1) yb = c->h - 1;
    for (int y = ya; y <= yb; y++)
        for (int x = xa; x <= xb; x++) {
            float px = (float)x + 0.5f - ax, py = (float)y + 0.5f - ay;
            float t = px * ux + py * uy, n = fabsf(px * uy - py * ux);
            ink(c, x, y, clamp01(hw + 0.5f - n) * clamp01(0.5f + t) * clamp01(0.5f + len - t));
        }
}

/* A joint: a ring at (x, y), outer and hole radii. */
static void joint(cv_t *c, float x, float y, float ro, float ri)
{
    int xa = (int)floorf(x - ro - 1), xb = (int)ceilf(x + ro + 1), ya = (int)floorf(y - ro - 1), yb = (int)ceilf(y + ro + 1);
    for (int yy = ya; yy <= yb; yy++)
        for (int xx = xa; xx <= xb; xx++) {
            float dx = (float)xx + 0.5f - x, dy = (float)yy + 0.5f - y, d = sqrtf(dx * dx + dy * dy);
            ink(c, xx, yy, clamp01(0.5f + ro - d) * clamp01(0.5f + d - ri));
        }
}

static void polar(const at_geom_t *g, float deg, float r, float *x, float *y)
{
    *x = (float)g->cx + r * sinf(deg * DEG);
    *y = (float)g->cy - r * cosf(deg * DEG);
}

/* Each radar's mark outside the far ring, where it faces: a wedge pointing in (the bar's blue), drawn
 * straight onto the picture. */
static void face_mark(uint16_t *bg, int w, int h, const at_geom_t *g, float deg)
{
    float R = (float)g->R, r0 = R + 2.0f, r1 = R + fmaxf(5.0f, R * 0.09f), half = fmaxf(2.6f, R * 0.045f);
    float tx, ty, b1x, b1y, b2x, b2y;
    polar(g, deg, r0, &tx, &ty);   /* its point, at the ring */
    float bx, by;
    polar(g, deg, r1, &bx, &by);
    float sx = cosf(deg * DEG), sy = sinf(deg * DEG);   /* across it */
    b1x = bx - sx * half, b1y = by - sy * half, b2x = bx + sx * half, b2y = by + sy * half;
    int xa = (int)floorf(fminf(tx, fminf(b1x, b2x))) - 1, xb = (int)ceilf(fmaxf(tx, fmaxf(b1x, b2x))) + 1;
    int ya = (int)floorf(fminf(ty, fminf(b1y, b2y))) - 1, yb = (int)ceilf(fmaxf(ty, fmaxf(b1y, b2y))) + 1;
    const float P[3][2] = { { tx, ty }, { b1x, b1y }, { b2x, b2y } };
    float area = (P[1][0] - P[0][0]) * (P[2][1] - P[0][1]) - (P[2][0] - P[0][0]) * (P[1][1] - P[0][1]);
    float sgn = area < 0 ? -1.0f : 1.0f;
    for (int y = ya; y <= yb; y++)
        for (int x = xa; x <= xb; x++) {
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            float px = (float)x + 0.5f, py = (float)y + 0.5f, a = 1.0f;
            for (int e = 0; e < 3; e++) {   /* inside each edge, by its signed distance */
                const float *p0 = P[e], *p1 = P[(e + 1) % 3];
                float ex = p1[0] - p0[0], ey = p1[1] - p0[1], el = sqrtf(ex * ex + ey * ey);
                if (el <= 0) continue;
                float dd = sgn * (ex * (py - p0[1]) - ey * (px - p0[0])) / el;
                a *= clamp01(0.5f + dd);
            }
            bg[y * w + x] = over(bg[y * w + x], k_bar, a);
        }
}

void at_draw_bg(uint16_t *bg, uint8_t *lines, int w, int h, const at_geom_t *g)
{
    memset(lines, 0, (size_t)w * (size_t)h);
    cv_t c = { lines, w, h };
    float cx = (float)g->cx, cy = (float)g->cy, R = (float)g->R, st = fmaxf(1.6f, R * 0.03f);
    /* the far ring, and the ring inside it in four pieces closed by ticks (the fan's three, all round) */
    arc(&c, cx, cy, R, 0, 360, st);
    float rb = R * 0.94f;
    for (int q = 0; q < 4; q++) {
        float a0 = q * 90.0f + 14.0f, a1 = q * 90.0f + 76.0f;
        arc(&c, cx, cy, rb, a0, a1, st);
        for (int e = 0; e < 2; e++) {
            float a = e ? a1 : a0, x0, y0, x1, y1;
            polar(g, a, rb - st * 0.5f, &x0, &y0);
            polar(g, a, R + st * 0.5f, &x1, &y1);
            seg(&c, x0, y0, x1, y1, st);
        }
    }
    /* the inner ring and its four brackets, their ticks in to it */
    float rd = R * 0.475f, rk = R * 0.54f;
    arc(&c, cx, cy, rd, 0, 360, st);
    for (int q = 0; q < 4; q++) {
        float a0 = q * 90.0f + 21.0f, a1 = q * 90.0f + 69.0f;
        arc(&c, cx, cy, rk, a0, a1, st);
        for (int e = 0; e < 2; e++) {
            float a = e ? a1 : a0, x0, y0, x1, y1;
            polar(g, a, rd, &x0, &y0);
            polar(g, a, rk + st * 0.5f, &x1, &y1);
            seg(&c, x0, y0, x1, y1, st);
        }
    }
    /* eight spokes and their joints: the four straight ones in near the middle (the front's out past the
     * rim, longer), the four between them to the inner ring */
    float jo = fmaxf(2.4f, R * 0.035f), ji = jo * 0.42f;
    for (int k = 0; k < 8; k++) {
        float a = k * 45.0f, rj = k % 2 ? R * 0.40f : R * 0.25f, rout = k == 0 ? R * 1.10f : R * 1.04f;
        if (rout * 1.0f > cy && k == 0) rout = cy - 1.0f;   /* the front's within the canvas */
        float x0, y0, x1, y1, jx, jy;
        polar(g, a, rout, &x0, &y0);
        polar(g, a, rj + jo, &x1, &y1);
        seg(&c, x0, y0, x1, y1, st);
        polar(g, a, rj, &jx, &jy);
        joint(&c, jx, jy, jo, ji);
    }
    /* the array itself */
    joint(&c, cx, cy, jo * 1.3f, ji * 1.3f);

    for (int i = 0, n = w * h; i < n; i++) bg[i] = over(pack(k_navy[0], k_navy[1], k_navy[2]), k_line, (float)lines[i] / 255.0f);
    for (int k = 0; k < g->nface && k < AT_FACES; k++) face_mark(bg, w, h, g, (float)g->face[k]);
}

void at_spot(const at_geom_t *g, float reach, float x, float y, float *px, float *py)
{
    if (reach <= 0) reach = 6.0f;
    float d = sqrtf(x * x + y * y), f = d / reach;
    if (f > 1.0f) f = 1.0f;
    float b = atan2f(x, y);
    *px = (float)g->cx + f * (float)g->R * sinf(b);
    *py = (float)g->cy - f * (float)g->R * cosf(b);
}

float at_reach(float x, float y, float reach)
{
    if (reach <= 0) reach = 6.0f;
    float f = sqrtf(x * x + y * y) / reach;
    return f > 1.0f ? 1.0f : f;
}

void at_draw(uint16_t *px, const uint16_t *bg, const uint8_t *lines, int w, int h, const at_geom_t *g, float reach,
             float wave, const at_blob_t *b, int nb)
{
    memcpy(px, bg, (size_t)w * (size_t)h * sizeof(uint16_t));
    float cx = (float)g->cx, cy = (float)g->cy, R = (float)g->R;
    /* the wave: out from the middle every way, under the line art */
    if (wave >= 0) {
        float r = wave * R, hw = fmaxf(1.6f, R * 0.035f), rout = r + hw + 1.0f, rin = r - hw - 1.0f;
        float fade = wave > 1.0f ? clamp01((AT_WAVE_END - wave) / (AT_WAVE_END - 1.0f)) : 1.0f;
        int ya = (int)floorf(cy - rout), yb = (int)ceilf(cy + rout);
        if (ya < 0) ya = 0;
        if (yb > h - 1) yb = h - 1;
        for (int y = ya; y <= yb; y++) {
            float dy = (float)y + 0.5f - cy, o2 = rout * rout - dy * dy;
            if (o2 <= 0) continue;
            float xo = sqrtf(o2), i2 = rin * rin - dy * dy, xi = i2 > 0 ? sqrtf(i2) : 0.0f;
            for (int side = 0; side < 2; side++) {
                float a = side ? cx - xo : (i2 > 0 ? cx + xi : cx - xo), e = side ? cx - xi : cx + xo;
                int xa = (int)floorf(a), xb = (int)ceilf(e);
                if (xa < 0) xa = 0;
                if (xb > w - 1) xb = w - 1;
                for (int x = xa; x <= xb; x++) {
                    float dx = (float)x + 0.5f - cx, d = sqrtf(dx * dx + dy * dy);
                    float cov = clamp01(hw + 0.5f - fabsf(d - r)) * fade;
                    if (cov <= 0) continue;
                    uint16_t p = over(bg[y * w + x], k_wave, WAVE_A * cov);
                    px[y * w + x] = over(p, k_line, (float)lines[y * w + x] / 255.0f);
                }
                if (i2 <= 0) break;
            }
        }
    }
    /* the people: soft white blobs, solid then a Gaussian edge */
    float bi = fmaxf(3.0f, R * 0.05f), sg = fmaxf(1.6f, R * 0.022f), bo = bi + 3.5f * sg;
    for (int i = 0; i < nb; i++) {
        if (b[i].lit <= 0.0f) continue;
        float bx, by;
        at_spot(g, reach, b[i].x, b[i].y, &bx, &by);
        int xa = (int)floorf(bx - bo), xb = (int)ceilf(bx + bo), ya = (int)floorf(by - bo), yb = (int)ceilf(by + bo);
        if (xa < 0) xa = 0;
        if (ya < 0) ya = 0;
        if (xb > w - 1) xb = w - 1;
        if (yb > h - 1) yb = h - 1;
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                float dx = (float)x + 0.5f - bx, dy = (float)y + 0.5f - by, d = sqrtf(dx * dx + dy * dy);
                if (d >= bo) continue;
                float e = d <= bi ? 0.0f : (d - bi) / sg, a = expf(-0.5f * e * e) * b[i].lit;
                if (a > 0.004f) px[y * w + x] = over(px[y * w + x], k_blob, a);
            }
    }
}

int at_diff(const uint16_t *a, const uint16_t *b, int w, int h, at_rect_t *r, int max)
{
    int n = 0;
    for (int y0 = 0; y0 < h; y0 += AT_BAND) {
        int y1 = y0 + AT_BAND < h ? y0 + AT_BAND : h;
        int run0 = -1, last = -1;
        for (int x = 0; x <= w; x++) {
            int ch = 0;
            if (x < w)
                for (int y = y0; y < y1 && !ch; y++) ch = a[y * w + x] != b[y * w + x];
            if (ch) {
                if (run0 >= 0 && x - last > AT_JOIN) {   /* far from the run: the run ends where it last changed */
                    if (n >= max) return -1;
                    r[n].x = (int16_t)run0, r[n].y = (int16_t)y0, r[n].w = (int16_t)(last + 1 - run0), r[n].h = (int16_t)(y1 - y0);
                    n++;
                    run0 = -1;
                }
                if (run0 < 0) run0 = x;
                last = x;
            }
            if (x == w && run0 >= 0) {
                if (n >= max) return -1;
                r[n].x = (int16_t)run0, r[n].y = (int16_t)y0, r[n].w = (int16_t)(last + 1 - run0), r[n].h = (int16_t)(y1 - y0);
                n++;
            }
        }
    }
    return n;
}
