/*
 * tracker_core.c - the motion tracker screen (tracker_core.h).
 *
 * Every shape is drawn by its coverage of each pixel (anti-aliased, no glow): rings and arcs row by row over
 * just the pixels near them, so a frame stays cheap on the S3 (the wave is the only big thing that moves).
 */
#include "tracker_core.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>


/* ------------------------------------------------- the reference picture's measures (pixels of 1566 x 984) */
#define REF_H      984.0f
#define CX         781.0f      /* the fan's centre */
#define CY         781.0f
#define WAVE_CY    915.0f      /* the wave goes out from the notch, where the tracker is */
#define STROKE     11.0f       /* the line art */
#define RA         749.5f      /* the far ring */
#define RB         705.0f      /* the ring inside it, in three pieces */
#define RD         356.0f      /* the inner ring */
#define RK         406.0f      /* the inner brackets' arcs */
#define RK_OUT     418.0f      /* their ticks run from the inner ring out to here */
#define JOINT_R    386.0f      /* the 45-degree spokes' joints */
#define SPOKE_OUT  777.0f      /* the 45-degree spokes start just past the far ring */
#define BAR_Y      810.0f      /* the base bar's top */
#define NOTCH_SH   832.5f      /* the notch: straight down from the bar's top to here (its shoulders), */
#define NOTCH_Y    898.2f      /* then in on a slant to its floor */
#define NOTCH_TOP  168.5f      /* half its width down its shoulders */
#define NOTCH_BOT  74.8f       /* half its width at its floor */
#define BASE_YL    757.5f      /* the baseline: its left run, and its right a little higher, as the picture has it */
#define BASE_YR    753.0f
#define BASE_W     10.0f
#define WAVE_W     25.0f       /* the wave front's band */
#define BLOB_IN    36.0f       /* a blob is solid this far out, then soft: half at 51, gone by 80 (a Gaussian, */
#define BLOB_SIG   13.5f       /* this wide), the picture's own; scaled with the canvas's width, about 7 % of it */
#define BLOB_OUT   80.0f
#define REF_W      1566.0f
#define BIG_TOP    808.0f      /* the metres, measured off the picture: the whole metres' capitals, top and */
#define BIG_CAP    58.0f       /* height; the decimals' (raised); the m's x-height and its foot (low) */
#define SMALL_TOP  816.0f
#define SMALL_CAP  31.0f
#define M_FOOT     876.0f
#define M_XH       18.0f
#define FIELD_Y    955.0f      /* the fields' baseline */
#define FIELD_X    78.0f       /* the fields' margin from the canvas's sides */

/* the colours */
#define NAVY_R 0
#define NAVY_G 25
#define NAVY_B 89
static const uint8_t k_line[3] = { 85, 178, 253 };
static const uint8_t k_bar[3] = { 53, 134, 255 };
static const uint8_t k_coral[3] = { 242, 131, 122 };
static const uint8_t k_field[3] = { 192, 218, 253 };
static const uint8_t k_wave[3] = { 174, 217, 231 };
static const uint8_t k_blob[3] = { 229, 232, 238 };
#define WAVE_A 0.5f

/* ------------------------------------------------------------------- pixels */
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

/* The canvas and the reference's place on it: x = ox + rx * s, y = ry * s. A frame draws only within its
 * clip (x0 <= x < x1, y0 <= y < y1): the whole canvas, or one of tracker_dirty's rectangles. */
typedef struct {
    uint16_t *px;
    uint8_t *cov;      /* the line art's coverage, while the background is drawn */
    int w, h;
    float s, ox;
    int x0, y0, x1, y1;
} cv_t;

static cv_t cv_of(uint16_t *px, uint8_t *cov, int w, int h)
{
    cv_t c;
    c.px = px;
    c.cov = cov;
    c.w = w;
    c.h = h;
    c.s = (float)h / REF_H;
    c.ox = (float)w * 0.5f - CX * c.s;
    c.x0 = c.y0 = 0;
    c.x1 = w;
    c.y1 = h;
    return c;
}

static inline float X(const cv_t *c, float rx) { return c->ox + rx * c->s; }
static inline float Y(const cv_t *c, float ry) { return ry * c->s; }

/* Line art goes into the coverage map (the most of any shape at each pixel); it is painted after. */
static inline void ink(cv_t *c, int x, int y, float a)
{
    if (a <= 0.0f || x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    int v = (int)(a * 255.0f + 0.5f);
    uint8_t *p = &c->cov[y * c->w + x];
    if (v > *p) *p = (uint8_t)(v > 255 ? 255 : v);
}

/* ------------------------------------------------------------------- shapes */
/* An arc of the line art: radius r (reference pixels) about the fan's centre, from a0 to a1 degrees from
 * straight up (+ to the right), stroke wide, square ends; nothing at or below the base bar. Row by row,
 * over just the pixels near the circle. */
static void arc(cv_t *c, float r, float a0, float a1, float stroke)
{
    float cx = X(c, CX), cy = Y(c, CY), R = r * c->s, hw = stroke * c->s * 0.5f;
    float rin = R - hw - 1.0f, rout = R + hw + 1.0f;
    if (rin < 0) rin = 0;
    int y0 = (int)floorf(cy - rout), y1 = (int)ceilf(cy + rout), ybar = (int)ceilf(Y(c, BAR_Y));
    if (y0 < 0) y0 = 0;
    if (y1 > ybar) y1 = ybar;
    if (y1 > c->h - 1) y1 = c->h - 1;
    const float k = 3.14159265f / 180.0f;
    for (int y = y0; y <= y1; y++) {
        float dy = cy - ((float)y + 0.5f);
        float o2 = rout * rout - dy * dy;
        if (o2 <= 0) continue;
        float xo = sqrtf(o2), i2 = rin * rin - dy * dy, xi = i2 > 0 ? sqrtf(i2) : 0.0f;
        /* the right span, then the left; a row past the inner circle is one span, the whole chord */
        for (int side = 0; side < 2; side++) {
            float a = side ? cx - xo : (i2 > 0 ? cx + xi : cx - xo), b = side ? cx - xi : cx + xo;
            int xa = (int)floorf(a), xb = (int)ceilf(b);
            if (xa < 0) xa = 0;
            if (xb > c->w - 1) xb = c->w - 1;
            for (int x = xa; x <= xb; x++) {
                float dx = ((float)x + 0.5f) - cx;
                float d = sqrtf(dx * dx + dy * dy);
                float cr = clamp01(hw + 0.5f - fabsf(d - R));
                if (cr <= 0) continue;
                float th = atan2f(dx, dy) / k;   /* degrees from straight up */
                float e0 = (th - a0) * k * d, e1 = (a1 - th) * k * d;
                float ca = clamp01(0.5f + e0) * clamp01(0.5f + e1);
                ink(c, x, y, cr * ca);
            }
            if (i2 <= 0) break;   /* one span: the whole chord */
        }
    }
}

/* A straight line of the line art from (x0, y0) to (x1, y1) (reference pixels), square ends. */
static void seg(cv_t *c, float x0, float y0, float x1, float y1, float stroke)
{
    float ax = X(c, x0), ay = Y(c, y0), bx = X(c, x1), by = Y(c, y1), hw = stroke * c->s * 0.5f;
    float vx = bx - ax, vy = by - ay, len = sqrtf(vx * vx + vy * vy);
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
            float a = clamp01(hw + 0.5f - n) * clamp01(0.5f + t) * clamp01(0.5f + len - t);
            ink(c, x, y, a);
        }
}

/* A joint: a ring of the line art at (x, y), outer and hole radii (reference pixels). */
static void joint(cv_t *c, float x, float y, float rout, float rin)
{
    float cx = X(c, x), cy = Y(c, y), Ro = rout * c->s, Ri = rin * c->s;
    int xa = (int)floorf(cx - Ro - 1), xb = (int)ceilf(cx + Ro + 1), ya = (int)floorf(cy - Ro - 1), yb = (int)ceilf(cy + Ro + 1);
    for (int yy = ya; yy <= yb; yy++)
        for (int xx = xa; xx <= xb; xx++) {
            float dx = (float)xx + 0.5f - cx, dy = (float)yy + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
            ink(c, xx, yy, clamp01(0.5f + Ro - d) * clamp01(0.5f + d - Ri));
        }
}

/* ------------------------------------------------------------------- text */
/* The shell's smooth font (font_aa_data.h, one copy in the firmware: shell.cpp's), handed in: each size sz
 * a cell 4sz x 5sz+1, and where its capitals sit in it, from its "H". */
#define SZ_MAX 16
static const uint8_t *s_font_px;
static const uint32_t *s_font_off;
static int s_smin = 2, s_smax = 1;
static int s_cap_top[SZ_MAX + 1], s_base[SZ_MAX + 1], s_xh_top[SZ_MAX + 1], s_metrics;

void tracker_font(const uint8_t *px, const uint32_t *off, int smin, int smax)
{
    s_font_px = px;
    s_font_off = off;
    s_smin = smin;
    s_smax = smax > SZ_MAX ? SZ_MAX : smax;
    s_metrics = 0;
}

static const uint8_t *glyph(int sz, char ch)
{
    if (ch < 32 || ch > 126) ch = '?';
    int cw = 4 * sz, chh = 5 * sz + 1;
    return s_font_px + s_font_off[sz - s_smin] + (size_t)(ch - 32) * (size_t)(cw * chh / 2);
}

static inline int gpx(const uint8_t *g, int cw, int i, int j)
{
    int k = j * cw + i;
    uint8_t b = g[k >> 1];
    return (k & 1) ? (b & 0x0f) : (b >> 4);
}

static void metrics(void)
{
    if (s_metrics || !s_font_px) return;
    for (int sz = s_smin; sz <= s_smax; sz++) {
        const uint8_t *g = glyph(sz, 'H');
        int cw = 4 * sz, chh = 5 * sz + 1, top = -1, bot = -1;
        for (int j = 0; j < chh; j++)
            for (int i = 0; i < cw; i++)
                if (gpx(g, cw, i, j) > 7) {
                    if (top < 0) top = j;
                    bot = j;
                }
        s_cap_top[sz] = top < 0 ? 0 : top;
        s_base[sz] = bot < 0 ? chh - 1 : bot;
        const uint8_t *x = glyph(sz, 'x');   /* and the top of its lower case */
        int xt = -1;
        for (int j = 0; j < chh && xt < 0; j++)
            for (int i = 0; i < cw; i++)
                if (gpx(x, cw, i, j) > 7) {
                    xt = j;
                    break;
                }
        s_xh_top[sz] = xt < 0 ? s_cap_top[sz] : xt;
    }
    s_metrics = 1;
}

/* The size whose capitals stand closest to cap pixels tall. */
static int size_for(float cap)
{
    metrics();
    int best = s_smin;
    float bd = 1e9f;
    for (int sz = s_smin; sz <= s_smax; sz++) {
        float d = fabsf((float)(s_base[sz] - s_cap_top[sz] + 1) - cap);
        if (d < bd) bd = d, best = sz;
    }
    return best;
}

/* How wide t is at size sz: the dot takes half a cell ("6.542" reads as one number). */
static int text_w(const char *t, int sz)
{
    int w = 0;
    for (; *t; t++) w += *t == '.' ? 2 * sz : 4 * sz;
    return w;
}

/* t at size sz in colour col, its capitals' baseline at y, starting at x (canvas pixels). */
static void text(cv_t *c, int x, int y, const char *t, int sz, const uint8_t col[3])
{
    metrics();
    if (!s_font_px) return;
    int cw = 4 * sz, chh = 5 * sz + 1, top = y - s_base[sz];
    for (; *t; t++) {
        const uint8_t *g = glyph(sz, *t);
        int narrow = *t == '.', sx = narrow ? -sz : 0;   /* the dot centred in its half cell */
        for (int j = 0; j < chh; j++) {
            int yy = top + j;
            if (yy < c->y0 || yy >= c->y1) continue;
            for (int i = 0; i < cw; i++) {
                int xx = x + sx + i;
                if (xx < c->x0 || xx >= c->x1) continue;
                int a = gpx(g, cw, i, j);
                if (a) c->px[yy * c->w + xx] = over(c->px[yy * c->w + xx], col, (float)a / 15.0f);
            }
        }
        x += narrow ? 2 * sz : cw;
    }
}

/* ---------------------------------------------------- text at any size, spaced by its ink */
/* The size to draw at px tall (its capitals, or with xh its x-height) and the scale to it: the smallest
 * size at least that tall (shrunk, it stays smooth), else the biggest, grown. */
static int pick(float px, int xh, float *k)
{
    metrics();
    int best = s_smax;
    for (int sz = s_smin; sz <= s_smax; sz++) {
        int h = s_base[sz] - (xh ? s_xh_top[sz] : s_cap_top[sz]) + 1;
        if ((float)h >= px) {
            best = sz;
            break;
        }
    }
    int h = s_base[best] - (xh ? s_xh_top[best] : s_cap_top[best]) + 1;
    *k = px / (float)(h > 0 ? h : 1);
    return best;
}

/* The glyph's ink: its first and last columns (a space: none, -1). */
static void ink_cols(int sz, char ch, int *l, int *r)
{
    const uint8_t *g = glyph(sz, ch);
    int cw = 4 * sz, chh = 5 * sz + 1;
    *l = cw;
    *r = -1;
    for (int i = 0; i < cw; i++)
        for (int j = 0; j < chh; j++)
            if (gpx(g, cw, i, j) >= 3) {
                if (i < *l) *l = i;
                if (i > *r) *r = i;
                break;
            }
}

/* One glyph unpacked (its alpha, 0..15, row by row), the font's biggest cell at most (size 9: 36 x 46).
 * A zero leaves out the dot in its middle: the picture's zero is a plain ring. */
#define GL_MAX (36 * 46)
static uint8_t s_gl[GL_MAX];

static int glyph_unpack(int sz, char ch)
{
    int cw = 4 * sz, chh = 5 * sz + 1, n = cw * chh;
    if (n > GL_MAX) return 0;
    const uint8_t *g = glyph(sz, ch);
    for (int j = 0; j < chh; j++)
        for (int i = 0; i < cw; i++) s_gl[j * cw + i] = (uint8_t)gpx(g, cw, i, j);
    if (ch != '0') return 1;
    /* its counter, the gap between its two strokes on a row a third of the way down (clear there), cleared
     * through its middle rows, where the dot is (at small sizes the dot touches the strokes) */
    metrics();
    int top = s_cap_top[sz], h = s_base[sz] - top + 1, jr = top + h / 3;
    int i = 0;
    while (i < cw && s_gl[jr * cw + i] < 6) i++;   /* the left stroke */
    while (i < cw && s_gl[jr * cw + i] >= 6) i++;
    int g0 = i;
    while (i < cw && s_gl[jr * cw + i] < 6) i++;   /* the gap, to the right stroke */
    int g1 = i - 1;
    if (g0 >= cw || i >= cw || g1 < g0) return 1;
    int j0 = top + (h * 3) / 10, j1 = top + (h * 7 + 9) / 10;
    for (int j = j0; j <= j1 && j < chh; j++)
        for (int x = g0; x <= g1; x++) s_gl[j * cw + x] = 0;
    return 1;
}

/* The unpacked glyph's alpha (0..15) at (u, v) in its cell, between its pixels' centres; 0 outside. */
static float sample(int cw, int chh, float u, float v)
{
    int i0 = (int)floorf(u), j0 = (int)floorf(v);
    float fu = u - (float)i0, fv = v - (float)j0, a = 0;
    for (int dj = 0; dj < 2; dj++)
        for (int di = 0; di < 2; di++) {
            int i = i0 + di, j = j0 + dj;
            if (i < 0 || j < 0 || i >= cw || j >= chh) continue;
            a += (float)s_gl[j * cw + i] * (di ? fu : 1 - fu) * (dj ? fv : 1 - fv);
        }
    return a;
}

/* ch of size sz drawn k times as big, smoothed (each pixel the mean of 4 x 4 samples): its ink's left
 * edge at x, its baseline at base (canvas pixels). Its ink's width. */
static float glyph_k(cv_t *c, float x, float base, char ch, int sz, float k, const uint8_t col[3])
{
    int l, r;
    ink_cols(sz, ch, &l, &r);
    if (r < 0) return 0.3f * k * (float)(s_base[sz] - s_cap_top[sz] + 1);   /* a space */
    float wk = (float)(r - l + 1) * k;
    int cw = 4 * sz, chh = 5 * sz + 1;
    float ox = x - (float)l * k, oy = base - (float)(s_base[sz] + 1) * k;
    int xa = (int)floorf(x) - 1, xb = (int)ceilf(x + wk) + 1;
    int ya = (int)floorf(oy) - 1, yb = (int)ceilf(oy + (float)chh * k) + 1;
    if (xa < c->x0) xa = c->x0;
    if (ya < c->y0) ya = c->y0;
    if (xb > c->x1) xb = c->x1;
    if (yb > c->y1) yb = c->y1;
    if (xa >= xb || ya >= yb || !glyph_unpack(sz, ch)) return wk;   /* none of it within the clip */
    for (int py = ya; py < yb; py++)
        for (int px = xa; px < xb; px++) {
            float acc = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float u = ((float)px + ((float)sx + 0.5f) * 0.25f - ox) / k - 0.5f;
                    float v = ((float)py + ((float)sy + 0.5f) * 0.25f - oy) / k - 0.5f;
                    acc += sample(cw, chh, u, v);
                }
            float a = acc / (16.0f * 15.0f);
            if (a > 0.01f) c->px[py * c->w + px] = over(c->px[py * c->w + px], col, a);
        }
    return wk;
}

/* Boxes of pixels: x0 <= x < x1, y0 <= y < y1 (b[0..3]); empty to start, grown to take in each part. */
static void box_none(int b[4])
{
    b[0] = b[1] = INT_MAX;
    b[2] = b[3] = INT_MIN;
}

static void box_add(int b[4], int x0, int y0, int x1, int y1)
{
    if (x0 >= x1 || y0 >= y1) return;
    if (x0 < b[0]) b[0] = x0;
    if (y0 < b[1]) b[1] = y0;
    if (x1 > b[2]) b[2] = x1;
    if (y1 > b[3]) b[3] = y1;
}

static int box_hits(const cv_t *c, const int b[4])
{
    return b[0] < b[2] && b[1] < b[3] && b[0] < c->x1 && b[2] > c->x0 && b[1] < c->y1 && b[3] > c->y0;
}

/* A run of text: each glyph's ink gap apart. Drawn (col non-NULL) or only measured: its width. box
 * (non-NULL): the pixels its glyphs would draw on (glyph_k's), taken in. */
static float run(cv_t *c, float x, float base, const char *t, int sz, float k, float gap, const uint8_t *col, int *box)
{
    float x0 = x;
    for (int i = 0; t[i]; i++) {
        int l, r;
        ink_cols(sz, t[i], &l, &r);
        float w = r < 0 ? 0.3f * k * (float)(s_base[sz] - s_cap_top[sz] + 1) : (float)(r - l + 1) * k;
        if (col && r >= 0) glyph_k(c, x, base, t[i], sz, k, col);
        if (box && r >= 0) {
            float oy = base - (float)(s_base[sz] + 1) * k;
            box_add(box, (int)floorf(x) - 1, (int)floorf(oy) - 1, (int)ceilf(x + w) + 1, (int)ceilf(oy + (float)(5 * sz + 1) * k) + 1);
        }
        x += w + (t[i + 1] ? gap : 0.0f);
    }
    return x - x0;
}

/* ------------------------------------------------------------------- the art */
void tracker_spot(float x, float y, float range_m, float *rx, float *ry)
{
    if (range_m <= 0) range_m = 6.0f;
    float th = atan2f(x, y), R = sqrtf(x * x + y * y) / range_m * RA;
    *rx = CX + R * sinf(th);
    *ry = CY - R * cosf(th);
}

float tracker_reach(float x, float y, float range_m)
{
    float rx, ry;
    tracker_spot(x, y, range_m, &rx, &ry);
    return sqrtf((rx - CX) * (rx - CX) + (ry - WAVE_CY) * (ry - WAVE_CY));
}

int tracker_turn(float *x, float *y, float turn_deg)
{
    float d = sqrtf(*x * *x + *y * *y);
    float th = atan2f(*x, *y) - turn_deg * 3.14159265f / 180.0f;   /* radians from straight ahead, right + */
    while (th > 3.14159265f) th -= 6.2831853f;
    while (th < -3.14159265f) th += 6.2831853f;
    if (fabsf(th) > 1.5707964f) return 0;
    *x = d * sinf(th);
    *y = d * cosf(th);
    return 1;
}

float tracker_close(float d, float range_m)
{
    float r = range_m > 0.5f && !isnan(range_m) && !isinf(range_m) ? range_m : 6.0f;
    if (!(d >= 0) || isinf(d)) return 0.0f;   /* nobody placed (or NAN): the edge */
    return clamp01((r - d) / (r - 0.5f));
}

uint16_t tracker_tone_hz(float d, float range_m)
{
    return (uint16_t)(1733.0f + 517.0f * tracker_close(d, range_m) + 0.5f);
}

uint32_t tracker_tone_every_us(float d, float range_m)
{
    float c = tracker_close(d, range_m);
    return (uint32_t)((float)TRACKER_TONE_US - (float)(TRACKER_TONE_US - TRACKER_KNOCK_US) * c + 0.5f);
}

uint8_t tracker_vol(uint16_t hz, float L)
{
    float d = asinf(clamp01(L)) / (3.14159265f * 4000.0f) * (float)hz;
    if (d > 0.5f) d = 0.5f;
    int v = (int)(255.0f * sinf(3.14159265f * d) + 0.5f);
    return (uint8_t)(v < 1 ? 1 : v > 255 ? 255 : v);
}

#define KNOCK_STEP_US 8000u
#define KNOCK_STEPS 7
#define TONE_STEP_US 10000u

/* The knock: 185 a second for 18 ms, then down to 104, 8 ms a note, each as loud as the reference's own knock
 * is in the piezo's band (3 to 5 kHz) in those 8 ms: full for its first 24 ms, then dying away. */
static const struct { uint16_t hz; float L; } k_knock[KNOCK_STEPS] = {
    { 185, 1.0f }, { 185, 0.878f }, { 185, 0.994f }, { 128, 0.373f }, { 109, 0.308f }, { 105, 0.107f }, { 104, 0.044f },
};

/* The tone's loudness each 10 ms of its 0.9 s, of 255: the reference's own (its tone's envelope, the average of
 * its 12 cuts at their middles): in quickly, half up in 50 ms, a little unsteady, its loudest 0.22 s in, then
 * dying away. */
static const uint8_t k_tone_env[TRACKER_TONE_LEN_US / 10000u] = {
     12,  47,  74,  89, 107, 126, 143, 155, 167, 169, 132, 120, 111,  86,  62,
     69, 110, 136, 174, 209, 234, 247, 255, 254, 219, 228, 235, 186, 158, 132,
    108,  85,  77,  78,  59,  42,  25,  18,  24,  36,  51,  63,  72,  78,  79,
     70,  77,  77,  65,  53,  47,  39,  36,  37,  35,  29,  27,  28,  28,  27,
     22,  18,  16,  15,  17,  20,  19,  20,  21,  22,  21,  22,  24,  26,  24,
     23,  24,  20,  15,  12,  12,   9,   9,   8,   6,   6,   6,   6,   4,   3,
};

uint32_t tracker_sound_note(uint32_t since_knock_us, int32_t since_tone_us, uint16_t tone_hz, uint16_t *hz, uint8_t *vol)
{
    if (since_knock_us < KNOCK_STEPS * KNOCK_STEP_US) {
        uint32_t i = since_knock_us / KNOCK_STEP_US;
        *hz = k_knock[i].hz;
        *vol = tracker_vol(k_knock[i].hz, k_knock[i].L);
        return (i + 1) * KNOCK_STEP_US - since_knock_us;
    }
    if (since_tone_us >= 0 && (uint32_t)since_tone_us < TRACKER_TONE_LEN_US && tone_hz) {
        uint32_t i = (uint32_t)since_tone_us / TONE_STEP_US;
        *hz = tone_hz;
        *vol = tracker_vol(tone_hz, (float)k_tone_env[i] / 255.0f);
        return (i + 1) * TONE_STEP_US - (uint32_t)since_tone_us;
    }
    *hz = 0;
    *vol = 0;
    return UINT32_MAX;
}

void tracker_beat(int64_t now, int64_t k0, int64_t *t_cur, int64_t *t_next, uint16_t *t_hz, uint32_t every_us,
                  int64_t t_stop, uint16_t tone_hz, uint16_t *hz, uint8_t *vol, uint32_t *since_knock_us, int64_t *next)
{
    if (now < k0) now = k0;
    if (every_us < 1000) every_us = 1000;
    /* a tone due starts: the round moves on by how close they are now (caught up, were the timer late), its
     * pitch theirs now */
    while (*t_next >= 0 && *t_next < t_stop && now >= *t_next) {
        *t_cur = *t_next;
        *t_next = *t_cur + (int64_t)every_us;
        *t_hz = tone_hz;
    }
    int64_t since_k = (now - k0) % (int64_t)TRACKER_KNOCK_US;
    int64_t nx = now - since_k + (int64_t)TRACKER_KNOCK_US;   /* the next knock */
    if (*t_next >= 0 && *t_next < t_stop && *t_next < nx) nx = *t_next;
    int32_t since_t = *t_cur >= 0 && now - *t_cur < (int64_t)TRACKER_TONE_LEN_US ? (int32_t)(now - *t_cur) : -1;
    uint32_t until = tracker_sound_note((uint32_t)since_k, since_t, *t_hz, hz, vol);
    if (until != UINT32_MAX && now + (int64_t)until < nx) nx = now + (int64_t)until;
    *since_knock_us = (uint32_t)since_k;
    *next = nx;
}

void tracker_metres(float d, char *big, size_t nbig, char *small, size_t nsmall)
{
    if (!(d >= 0) || d > 99.99f) {
        snprintf(big, nbig, "--");
        if (nsmall) small[0] = 0;
        return;
    }
    int cm = (int)(d * 100.0f + 0.5f);
    snprintf(big, nbig, "%d", cm / 100);
    snprintf(small, nsmall, ".%02d", cm % 100);
}

void tracker_draw_bg(uint16_t *bg, uint8_t *lines, int w, int h)
{
    memset(lines, 0, (size_t)w * (size_t)h);
    cv_t c = cv_of(bg, lines, w, h);
    const float k = 3.14159265f / 180.0f;
    /* the far ring and the ring inside it, its three pieces closed by ticks */
    arc(&c, RA, -92, 92, STROKE);
    arc(&c, RB, -92, -66, STROKE);
    arc(&c, RB, -23, 23, STROKE);
    arc(&c, RB, 66, 92, STROKE);
    static const float ticks[4] = { -66, -23, 23, 66 };
    for (int i = 0; i < 4; i++) {
        float a = ticks[i] * k, r0 = RB - STROKE * 0.5f, r1 = RA + STROKE * 0.5f;
        seg(&c, CX + r0 * sinf(a), CY - r0 * cosf(a), CX + r1 * sinf(a), CY - r1 * cosf(a), STROKE);
    }
    /* the inner ring and its two brackets */
    arc(&c, RD, -94, 94, STROKE);
    arc(&c, RK, -66, -21, STROKE);
    arc(&c, RK, 21, 66, STROKE);
    static const float bt[4] = { -66, -21, 21, 66 };
    for (int i = 0; i < 4; i++) {
        float a = bt[i] * k;
        seg(&c, CX + RD * sinf(a), CY - RD * cosf(a), CX + RK_OUT * sinf(a), CY - RK_OUT * cosf(a), STROKE);
    }
    /* the spokes and their joints */
    const float jo = 20.0f, ji = 8.5f;
    seg(&c, CX, 0, CX, 588 - jo, STROKE);
    joint(&c, CX, 588, jo, ji);
    for (int side = -1; side <= 1; side += 2) {
        float a = side * 45 * k;
        seg(&c, CX + SPOKE_OUT * sinf(a), CY - SPOKE_OUT * cosf(a), CX + (JOINT_R + jo) * sinf(a), CY - (JOINT_R + jo) * cosf(a), STROKE);
        joint(&c, CX + JOINT_R * sinf(a), CY - JOINT_R * cosf(a), jo, ji);
    }
    /* the baseline, from each side of the canvas in to its joint (603 and 957.5: the picture's own) */
    seg(&c, -c.ox / c.s - 2, BASE_YL, 603.0f - 17.5f, BASE_YL, BASE_W);
    seg(&c, 957.5f + 19.0f, BASE_YR, ((float)w - c.ox) / c.s + 2, BASE_YR, BASE_W);
    joint(&c, 603.0f, BASE_YL, 17.5f, 8.0f);
    joint(&c, 957.5f, BASE_YR - 0.5f, 19.0f, 8.5f);

    /* the picture: navy, the line art over it, then the base bar and its notch */
    uint16_t navy = pack(NAVY_R, NAVY_G, NAVY_B);
    float ybar = Y(&c, BAR_Y), ysh = Y(&c, NOTCH_SH), ynotch = Y(&c, NOTCH_Y), cx = X(&c, CX);
    for (int y = 0; y < h; y++) {
        float yc = (float)y + 0.5f;
        float cb = clamp01(yc - ybar + 0.5f);   /* how much of this row is the bar */
        float half = 0;
        if (yc < ynotch) {   /* straight down its shoulders, then in on a slant */
            float t = clamp01((yc - ysh) / (ynotch - ysh));
            half = (NOTCH_TOP + (NOTCH_BOT - NOTCH_TOP) * t) * c.s;
        }
        float notch_floor = clamp01(ynotch - yc + 0.5f);   /* inside the notch's depth */
        for (int x = 0; x < w; x++) {
            uint16_t p = over(navy, k_line, (float)lines[y * w + x] / 255.0f);
            if (cb > 0) {
                float dx = fabsf((float)x + 0.5f - cx);
                float in_notch = clamp01(half - dx + 0.5f) * notch_floor;
                p = over(p, k_bar, cb * (1.0f - in_notch));
                if (cb >= 1.0f) lines[y * w + x] = 0;   /* no line art under the bar */
            }
            bg[y * w + x] = p;
        }
    }
}

/* The metres in the notch, as the picture has them ("41" ".71" "m"): the whole metres big, the decimals a
 * little over half as tall and raised (their top just under the big ones'), a small m sitting low, the three
 * centred; each glyph its ink apart. On a small screen nothing below a readable size. Drawn, or (box
 * non-NULL) only where they go. */
static void metres(cv_t *c, float d, int *box)
{
    char big[8], small[8];
    tracker_metres(d, big, sizeof big, small, sizeof small);
    if (!s_font_px) return;
    float cx = X(c, CX);
    float capb = fmaxf(BIG_CAP * c->s, 9.0f), caps = fmaxf(SMALL_CAP * c->s, 6.0f), xhm = fmaxf(M_XH * c->s, 4.0f);
    float kb, ks, km;
    int szb = pick(capb, 0, &kb), szs = pick(caps, 0, &ks), szm = pick(xhm, 1, &km);
    float gb = 0.26f * capb, gs = 0.20f * caps, gbs = 0.12f * capb, gsm = 0.40f * caps;   /* the decimals tight on the big digits */
    float baseb = Y(c, BIG_TOP) + capb, bases = Y(c, SMALL_TOP) + caps, basem = Y(c, M_FOOT);
    float wb = run(c, 0, 0, big, szb, kb, gb, NULL, NULL);
    float ws = small[0] ? run(c, 0, 0, small, szs, ks, gs, NULL, NULL) : 0.0f;
    float wm = small[0] ? run(c, 0, 0, "m", szm, km, 0, NULL, NULL) : 0.0f;
    float x0 = cx - (wb + (small[0] ? gbs + ws + gsm + wm : 0.0f)) * 0.5f;
    const uint8_t *col = box ? NULL : k_coral;
    run(c, x0, baseb, big, szb, kb, gb, col, box);
    if (small[0]) {
        run(c, x0 + wb + gbs, bases, small, szs, ks, gs, col, box);
        run(c, x0 + wb + gbs + ws + gsm, basem, "m", szm, km, 0, col, box);
    }
}

/* One of the bar's two fields (left: on its left): drawn, or (box non-NULL) only where it goes. */
static void field(cv_t *c, int left, const char *t, int *box)
{
    if (!t || !s_font_px) return;
    int szf = size_for(45.0f * c->s), yf = (int)(Y(c, FIELD_Y) + 0.5f), m = (int)(FIELD_X * c->s + 0.5f);
    int x = left ? m : c->w - m - text_w(t, szf);
    if (box) box_add(box, x - szf, yf - s_base[szf], x + text_w(t, szf) + szf, yf - s_base[szf] + 5 * szf + 1);   /* text()'s cells */
    else text(c, x, yf, t, szf, k_field);
}

/* Where frame t's text goes: the metres, the left field, the right. */
typedef struct {
    int m[4], l[4], r[4];
} text_at_t;

static void text_at(cv_t *c, const tracker_t *t, text_at_t *a)
{
    box_none(a->m);
    box_none(a->l);
    box_none(a->r);
    metres(c, t ? t->dist_m : -1.0f, a->m);
    if (t) {
        field(c, 1, t->left, a->l);
        field(c, 0, t->right, a->r);
    }
}

/* Frame t within c's clip: the background there, then the wave, the blobs, the metres and the fields. */
static void draw_in(cv_t *c, const uint16_t *bg, const uint8_t *lines, const tracker_t *t, const text_at_t *ta)
{
    int w = c->w;
    uint16_t *px = c->px;
    for (int y = c->y0; y < c->y1; y++)
        memcpy(px + (size_t)y * (size_t)w + c->x0, bg + (size_t)y * (size_t)w + c->x0, (size_t)(c->x1 - c->x0) * sizeof(uint16_t));
    float cx = X(c, CX), ybar = Y(c, BAR_Y);
    uint16_t navy = pack(NAVY_R, NAVY_G, NAVY_B);

    /* the wave front: under the line art, above the base bar only */
    if (t && t->wave >= 0) {
        float wcy = Y(c, WAVE_CY), R = t->wave * c->s, hw = WAVE_W * c->s * 0.5f;
        float rin = R - hw - 1.0f, rout = R + hw + 1.0f;
        if (rin < 0) rin = 0;
        int y0 = (int)floorf(wcy - rout), y1 = (int)ceilf(ybar) - 1;
        if (y0 < c->y0) y0 = c->y0;
        if (y1 > c->y1 - 1) y1 = c->y1 - 1;
        for (int y = y0; y <= y1; y++) {
            float dy = wcy - ((float)y + 0.5f);
            float o2 = rout * rout - dy * dy;
            if (o2 <= 0) continue;
            float xo = sqrtf(o2), i2 = rin * rin - dy * dy, xi = i2 > 0 ? sqrtf(i2) : 0.0f;
            float rowc = clamp01(ybar - ((float)y + 0.5f) + 0.5f);   /* stops at the bar's edge */
            for (int side = 0; side < 2; side++) {
                float a = side ? cx - xo : (i2 > 0 ? cx + xi : cx - xo), b = side ? cx - xi : cx + xo;
                int xa = (int)floorf(a), xb = (int)ceilf(b);
                if (xa < c->x0) xa = c->x0;
                if (xb > c->x1 - 1) xb = c->x1 - 1;
                for (int x = xa; x <= xb; x++) {
                    float dx = ((float)x + 0.5f) - cx, d = sqrtf(dx * dx + dy * dy);
                    float cov = clamp01(hw + 0.5f - fabsf(d - R)) * rowc;
                    if (cov <= 0) continue;
                    uint16_t p = over(navy, k_wave, WAVE_A * cov);
                    px[y * w + x] = over(p, k_line, (float)lines[y * w + x] / 255.0f);
                }
                if (i2 <= 0) break;
            }
        }
    }

    /* the people: soft white blobs over everything but the bar */
    if (t)
        for (int i = 0; i < t->nblob && i < TRACKER_BLOBS; i++) {
            const tracker_blob_t *b = &t->blob[i];
            if (b->lit <= 0.0f) continue;
            float rx, ry;
            tracker_spot(b->x, b->y, t->range_m, &rx, &ry);
            float bs = (float)w / REF_W;   /* the blobs scale with the canvas's width: about 7 % of it */
            float bx = X(c, rx), by = Y(c, ry), ri = BLOB_IN * bs, ro = BLOB_OUT * bs, sg = BLOB_SIG * bs;
            int xa = (int)floorf(bx - ro), xb = (int)ceilf(bx + ro), ya = (int)floorf(by - ro), yb = (int)ceilf(by + ro);
            if (xa < c->x0) xa = c->x0;
            if (ya < c->y0) ya = c->y0;
            if (xb > c->x1 - 1) xb = c->x1 - 1;
            if (yb > c->y1 - 1) yb = c->y1 - 1;
            if (yb > (int)ybar - 1) yb = (int)ybar - 1;
            for (int y = ya; y <= yb; y++)
                for (int x = xa; x <= xb; x++) {
                    float dx = (float)x + 0.5f - bx, dy = (float)y + 0.5f - by, d = sqrtf(dx * dx + dy * dy);
                    if (d >= ro) continue;
                    float e = d <= ri ? 0.0f : (d - ri) / sg;
                    float a = expf(-0.5f * e * e) * b->lit;   /* solid, then a Gaussian edge */
                    if (a > 0.004f) px[y * w + x] = over(px[y * w + x], k_blob, a);
                }
        }

    /* the metres in the notch and the bar's two fields, where the clip takes them in */
    if (box_hits(c, ta->m)) metres(c, t ? t->dist_m : -1.0f, NULL);
    if (t && box_hits(c, ta->l)) field(c, 1, t->left, NULL);
    if (t && box_hits(c, ta->r)) field(c, 0, t->right, NULL);
}

void tracker_draw(uint16_t *px, const uint16_t *bg, const uint8_t *lines, int w, int h, const tracker_t *t)
{
    cv_t c = cv_of(px, NULL, w, h);
    text_at_t ta;
    text_at(&c, t, &ta);
    draw_in(&c, bg, lines, t, &ta);
}

void tracker_draw_rects(uint16_t *px, const uint16_t *bg, const uint8_t *lines, int w, int h, const tracker_t *t,
                        const tracker_rect_t *r, int n)
{
    cv_t c = cv_of(px, NULL, w, h);
    text_at_t ta;
    text_at(&c, t, &ta);
    for (int i = 0; i < n; i++) {
        int x0 = r[i].x, y0 = r[i].y, x1 = x0 + r[i].w, y1 = y0 + r[i].h;
        c.x0 = x0 < 0 ? 0 : x0;
        c.y0 = y0 < 0 ? 0 : y0;
        c.x1 = x1 > w ? w : x1;
        c.y1 = y1 > h ? h : y1;
        if (c.x0 >= c.x1 || c.y0 >= c.y1) continue;
        draw_in(&c, bg, lines, t, &ta);
    }
}

/* ------------------------------------------------- what changed from one frame to the next */
#define BAND     8     /* the wave's rectangles: this many rows each, */
#define MERGE_PX 312   /* its left and right spans one rectangle when the pixels between them cost less than a second */

typedef struct {
    tracker_rect_t *r;
    int n, max, over, w, h;
} rects_t;

static void rect_add(rects_t *R, int x0, int y0, int x1, int y1)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > R->w) x1 = R->w;
    if (y1 > R->h) y1 = R->h;
    if (x0 >= x1 || y0 >= y1) return;
    if (R->n >= R->max) {
        R->over = 1;
        return;
    }
    tracker_rect_t *q = &R->r[R->n++];
    q->x = (int16_t)x0;
    q->y = (int16_t)y0;
    q->w = (int16_t)(x1 - x0);
    q->h = (int16_t)(y1 - y0);
}

static void rect_box(rects_t *R, const int b[4]) { rect_add(R, b[0], b[1], b[2], b[3]); }

/* The wave's pixels between radii rin and rout (canvas pixels) about the tracker, down to the bar, as the
 * wave draws them (its rows, its spans): in bands of rows, each its left and right spans or one across. */
static void ring_rects(const cv_t *c, float rin, float rout, rects_t *R)
{
    float cx = X(c, CX), wcy = Y(c, WAVE_CY), ybar = Y(c, BAR_Y);
    if (rin < 0) rin = 0;
    int y0 = (int)floorf(wcy - rout), y1 = (int)ceilf(ybar) - 1;
    if (y0 < 0) y0 = 0;
    if (y1 > c->h - 1) y1 = c->h - 1;
    for (int yb = y0; yb <= y1; yb += BAND) {
        int ye = yb + BAND - 1 < y1 ? yb + BAND - 1 : y1;
        int l0 = INT_MAX, l1 = INT_MIN, r0 = INT_MAX, r1 = INT_MIN;
        for (int y = yb; y <= ye; y++) {
            float dy = wcy - ((float)y + 0.5f);
            float o2 = rout * rout - dy * dy;
            if (o2 <= 0) continue;
            float xo = sqrtf(o2), i2 = rin * rin - dy * dy, xi = i2 > 0 ? sqrtf(i2) : 0.0f;
            int a0 = (int)floorf(cx - xo), b1 = (int)ceilf(cx + xo);
            int a1 = i2 > 0 ? (int)ceilf(cx - xi) : b1, b0 = i2 > 0 ? (int)floorf(cx + xi) : a0;
            if (a0 < l0) l0 = a0;
            if (a1 > l1) l1 = a1;
            if (b0 < r0) r0 = b0;
            if (b1 > r1) r1 = b1;
        }
        if (l0 > l1) continue;   /* none of its rows reach the ring */
        if ((r0 - l1 - 1) * (ye - yb + 1) < MERGE_PX) rect_add(R, l0, yb, r1 + 1, ye + 1);
        else {
            rect_add(R, l0, yb, l1 + 1, ye + 1);
            rect_add(R, r0, yb, r1 + 1, ye + 1);
        }
    }
}

/* The radii (canvas pixels) the wave at wave (reference pixels) draws between: the wave's own. */
static void wave_radii(const cv_t *c, float wave, float *rin, float *rout)
{
    float R = wave * c->s, hw = WAVE_W * c->s * 0.5f;
    *rin = R - hw - 1.0f;
    *rout = R + hw + 1.0f;
}

/* The pixels a lit blob draws on (draw_in's). */
static void blob_box(const cv_t *c, const tracker_blob_t *b, float range_m, int box[4])
{
    float rx, ry;
    tracker_spot(b->x, b->y, range_m, &rx, &ry);
    float bs = (float)c->w / REF_W, ro = BLOB_OUT * bs, ybar = Y(c, BAR_Y);
    float bx = X(c, rx), by = Y(c, ry);
    int xa = (int)floorf(bx - ro), xb = (int)ceilf(bx + ro), ya = (int)floorf(by - ro), yb = (int)ceilf(by + ro);
    if (yb > (int)ybar - 1) yb = (int)ybar - 1;
    box_none(box);
    box_add(box, xa, ya, xb + 1, yb + 1);
}

static int same_text(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }

int tracker_dirty(const tracker_t *a, const tracker_t *b, int w, int h, tracker_rect_t *r, int max)
{
    if (!a || !b || a->range_m != b->range_m) return -1;
    cv_t c = cv_of(NULL, NULL, w, h);
    rects_t R = { r, 0, max, 0, w, h };

    /* the wave where it was and where it is: one ring when they touch, else each */
    if (a->wave != b->wave) {
        float ai = 0, ao = 0, bi = 0, bo = 0;
        if (a->wave >= 0) wave_radii(&c, a->wave, &ai, &ao);
        if (b->wave >= 0) wave_radii(&c, b->wave, &bi, &bo);
        if (a->wave >= 0 && b->wave >= 0 && bi <= ao + 2.0f && ai <= bo + 2.0f) ring_rects(&c, fminf(ai, bi), fmaxf(ao, bo), &R);
        else {
            if (a->wave >= 0) ring_rects(&c, ai, ao, &R);
            if (b->wave >= 0) ring_rects(&c, bi, bo, &R);
        }
    }

    /* each blob moved, lit or faded: where it was and where it is (one box when they overlap) */
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        const tracker_blob_t *p = i < a->nblob ? &a->blob[i] : NULL, *q = i < b->nblob ? &b->blob[i] : NULL;
        int pd = p && p->lit > 0.0f, qd = q && q->lit > 0.0f;
        if (!pd && !qd) continue;
        if (pd && qd && p->x == q->x && p->y == q->y && p->lit == q->lit) continue;
        int bp[4], bq[4];
        if (pd) blob_box(&c, p, a->range_m, bp);
        if (qd) blob_box(&c, q, b->range_m, bq);
        if (pd && qd && bp[0] < bq[2] && bq[0] < bp[2] && bp[1] < bq[3] && bq[1] < bp[3]) {
            box_add(bp, bq[0], bq[1], bq[2], bq[3]);
            rect_box(&R, bp);
        } else {
            if (pd) rect_box(&R, bp);
            if (qd) rect_box(&R, bq);
        }
    }

    /* the metres and the fields whose text changed: where the old was and the new is */
    char ab[8], as[8], bb[8], bs[8];
    tracker_metres(a->dist_m, ab, sizeof ab, as, sizeof as);
    tracker_metres(b->dist_m, bb, sizeof bb, bs, sizeof bs);
    int mchg = strcmp(ab, bb) || strcmp(as, bs);
    int lchg = !same_text(a->left, b->left), rchg = !same_text(a->right, b->right);
    if (mchg || lchg || rchg) {
        text_at_t ta, tb;
        text_at(&c, a, &ta);
        text_at(&c, b, &tb);
        if (mchg) {
            box_add(ta.m, tb.m[0], tb.m[1], tb.m[2], tb.m[3]);
            rect_box(&R, ta.m);
        }
        if (lchg) {
            box_add(ta.l, tb.l[0], tb.l[1], tb.l[2], tb.l[3]);
            rect_box(&R, ta.l);
        }
        if (rchg) {
            box_add(ta.r, tb.r[0], tb.r[1], tb.r[2], tb.r[3]);
            rect_box(&R, ta.r);
        }
    }
    return R.over ? -1 : R.n;
}

/* ------------------------------------------------- the people between readings */
void tracker_rotate(float *x, float *y, float deg)
{
    float d = sqrtf(*x * *x + *y * *y), th = atan2f(*x, *y) + deg * 3.14159265f / 180.0f;
    *x = d * sinf(th);
    *y = d * cosf(th);
}

void tracker_follow_clear(tracker_follow_t *f)
{
    for (int i = 0; i < TRACKER_BLOBS; i++) f->s[i].id = 0;
}

void tracker_follow_read(tracker_follow_t *f, const float *xy, int n, uint32_t now)
{
    if (n < 0) n = 0;
    if (n > TRACKER_BLOBS) n = TRACKER_BLOBS;
    int took[TRACKER_BLOBS] = { 0 }, got[TRACKER_BLOBS] = { 0 };
    /* the closest pair of all, then the next, each within the gate: someone shown and someone placed */
    for (;;) {
        float best = TRACKER_FOLLOW_GATE_M * TRACKER_FOLLOW_GATE_M;
        int bi = -1, bj = -1;
        for (int i = 0; i < TRACKER_BLOBS; i++) {
            if (!f->s[i].id || got[i]) continue;
            for (int j = 0; j < n; j++) {
                if (took[j]) continue;
                float dx = xy[2 * j] - f->s[i].tx, dy = xy[2 * j + 1] - f->s[i].ty, d = dx * dx + dy * dy;
                if (d < best) {
                    best = d;
                    bi = i;
                    bj = j;
                }
            }
        }
        if (bi < 0) break;
        got[bi] = took[bj] = 1;
        f->s[bi].tx = xy[2 * bj];
        f->s[bi].ty = xy[2 * bj + 1];
        f->s[bi].seen_ms = now;
    }
    /* those shown that it no longer has: held a moment at their last place, then gone */
    for (int i = 0; i < TRACKER_BLOBS; i++)
        if (f->s[i].id && !got[i] && (uint32_t)(now - f->s[i].seen_ms) > TRACKER_FOLLOW_HOLD_MS) f->s[i].id = 0;
    /* the rest new: put straight where it placed them, in a free place (else the one longest unseen) */
    for (int j = 0; j < n; j++) {
        if (took[j]) continue;
        int k = -1;
        for (int i = 0; i < TRACKER_BLOBS && k < 0; i++)
            if (!f->s[i].id) k = i;
        if (k < 0)
            for (int i = 0; i < TRACKER_BLOBS; i++)
                if (!got[i] && (k < 0 || (int32_t)(f->s[i].seen_ms - f->s[k].seen_ms) < 0)) k = i;
        if (k < 0) break;
        tracker_slot_t *s = &f->s[k];
        if (++f->ids == 0) f->ids = 1;
        s->id = f->ids;
        s->x = s->tx = xy[2 * j];
        s->y = s->ty = xy[2 * j + 1];
        s->seen_ms = now;
        got[k] = 1;
    }
}

int tracker_follow_expire(tracker_follow_t *f, uint32_t now, uint32_t max_ms)
{
    int on = 0;
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        tracker_slot_t *s = &f->s[i];
        if (!s->id) continue;
        if ((int32_t)(now - s->seen_ms) > (int32_t)max_ms) s->id = 0;   /* (a reading after now: not old) */
        else on++;
    }
    return on;
}

void tracker_follow_step(tracker_follow_t *f, uint32_t dt_ms)
{
    float a = dt_ms >= 2000u ? 1.0f : 1.0f - expf(-(float)dt_ms / TRACKER_FOLLOW_TAU_MS);
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        tracker_slot_t *s = &f->s[i];
        if (!s->id) continue;
        s->x += (s->tx - s->x) * a;
        s->y += (s->ty - s->y) * a;
        if (fabsf(s->tx - s->x) < 0.001f && fabsf(s->ty - s->y) < 0.001f) {   /* there: no endless creep */
            s->x = s->tx;
            s->y = s->ty;
        }
    }
}
