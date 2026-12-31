/* fd_pins_core.c - FREEDRIVER's networks on the map (fd_pins_core.h). */
#include "fd_pins_core.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Round a place: straight up first, then the rest of that ring, then the one outside it. Any two are 18 px
 * apart at the least: two of the widest heads and the gap. */
static const int8_t k_spot[FP_SPOTS][2] = {
    { 0, -18 }, { 16, -9 }, { -16, -9 }, { 16, 9 }, { -16, 9 }, { 0, 18 },
    { 0, -36 }, { 18, -31 }, { -18, -31 }, { 32, -19 }, { -32, -19 }, { 36, 0 }, { -36, 0 },
    { 32, 19 }, { -32, 19 }, { 18, 31 }, { -18, 31 }, { 0, 36 },
};

int fp_radius(int kind, bool pin)
{
    if (!pin) return 3;
    return kind == FP_INET ? 8 : kind == FP_PORTAL ? 7 : 6;
}

void fp_world(double lat, double lon, double *u, double *v)
{
    const double s = sin(fmax(-85.0511, fmin(85.0511, lat)) * M_PI / 180);
    *u = (lon + 180.0) / 360.0;
    *v = 0.5 - log((1 + s) / (1 - s)) / (4 * M_PI);
}

/* Held within +-10^8 px, so sums of two stay in an int, and a position that is no number lands off the map. */
static int px(double d) { return d > -1e8 ? (d < 1e8 ? (int)lround(d) : 100000000) : -100000000; }

static bool before(const fp_net_t *nets, const fp_mark_t *a, const fp_mark_t *b)
{
    if (a->kind != b->kind) return a->kind < b->kind;
    if (nets[a->net].key != nets[b->net].key) return nets[a->net].key < nets[b->net].key;
    return a->net < b->net;
}

/* Clear of every head placed so far (the first k marks). */
static bool clear(const fp_mark_t *m, int k, int hx, int hy, int r)
{
    for (int i = 0; i < k; ++i) {
        if (!m[i].pin) continue;
        const int dx = hx - m[i].hx, dy = hy - m[i].hy, d = r + fp_radius(m[i].kind, true) + FP_GAP;
        if (dx >= d || dx <= -d || dy >= d || dy <= -d) continue;   /* (most are far off) */
        if (dx * dx + dy * dy < d * d) return false;
    }
    return true;
}

void fp_layout(const fp_net_t *nets, int n, double world_px, double u0, double v0, fp_mark_t *out)
{
    for (int i = 0; i < n; ++i) {
        fp_mark_t e;
        e.net = (uint8_t)i;
        e.kind = nets[i].kind < FP_KINDS ? nets[i].kind : FP_OPEN;
        e.pin = false;
        e.x = e.hx = px((nets[i].u - u0) * world_px);
        e.y = e.hy = px((nets[i].v - v0) * world_px);
        int j = i;                                 /* insertion sort: a hundred at most */
        for (; j > 0 && before(nets, &e, &out[j - 1]); --j) out[j] = out[j - 1];
        out[j] = e;
    }
    for (int i = 0; i < n; ++i) {
        fp_mark_t *e = &out[i];
        if (e->kind == FP_OPEN) continue;
        const int r = fp_radius(e->kind, true);
        for (int k = 0; k < FP_SPOTS && !e->pin; ++k) {
            const int hx = e->x + k_spot[k][0], hy = e->y + k_spot[k][1];
            if (!clear(out, i, hx, hy, r)) continue;
            e->pin = true;
            e->hx = hx;
            e->hy = hy;
        }
    }
}

/* How far x, y is from the line between the mark's head and its place. */
static double to_line(const fp_mark_t *m, int x, int y)
{
    const double ax = m->hx, ay = m->hy, bx = m->x - ax, by = m->y - ay, l = bx * bx + by * by;
    double t = l > 0 ? ((x - ax) * bx + (y - ay) * by) / l : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return hypot(x - (ax + t * bx), y - (ay + t * by));
}

int fp_hit(const fp_mark_t *m, int n, int x, int y)
{
    int best = -1;
    double bd = FP_REACH + 1e-6;
    for (int i = 0; i < n; ++i) {
        const double dx = (double)x - m[i].hx, dy = (double)y - m[i].hy;
        double d = hypot(dx, dy) - fp_radius(m[i].kind, m[i].pin);
        if (d > 0 && m[i].pin) d = fmin(d, to_line(&m[i], x, y));
        if (d < 0) d = 0;
        if (d < bd) {                              /* (a tie stays with the one before: the better) */
            bd = d;
            best = i;
        }
    }
    return best;
}

static bool inside(const fp_mark_t *m, fp_box_t b)
{
    return m->hx >= b.x && m->hx < b.x + b.w && m->hy >= b.y && m->hy < b.y + b.h;
}

int fp_next(const fp_mark_t *m, int n, int cur, fp_box_t in)
{
    for (int k = 1; k <= n; ++k) {
        const int i = ((cur < 0 ? -1 : cur) + k) % n;
        if (inside(&m[i], in)) return i;
    }
    return -1;
}

static bool meet(fp_box_t a, fp_box_t b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/* A pin's line and the dot of its place against a box (a dot has none). */
static bool line_in(const fp_mark_t *m, fp_box_t b)
{
    if (!m->pin) return false;
    const int x0 = b.x - 2, y0 = b.y - 2, x1 = b.x + b.w + 2, y1 = b.y + b.h + 2;   /* (2 px of line and its black edge) */
    if ((m->hx < x0 && m->x < x0) || (m->hx >= x1 && m->x >= x1) || (m->hy < y0 && m->y < y0) || (m->hy >= y1 && m->y >= y1))
        return false;                            /* (most are: a frame asks this of every mark) */
    for (int k = 0; k <= 12; ++k) {              /* 38 px at the longest: every 3 */
        const int x = m->hx + (m->x - m->hx) * k / 12, y = m->hy + (m->y - m->hy) * k / 12;
        if (x >= x0 && x < x1 && y >= y0 && y < y1) return true;
    }
    return false;
}

/* A head against a box: the nearest point of the box to its middle. */
static bool head_in(const fp_mark_t *m, fp_box_t b)
{
    const int r = fp_radius(m->kind, m->pin) + 1, x1 = b.x + b.w - 1, y1 = b.y + b.h - 1;
    if (m->hx + r < b.x || m->hx - r > x1 || m->hy + r < b.y || m->hy - r > y1) return false;
    const int dx = m->hx < b.x ? b.x - m->hx : m->hx > x1 ? m->hx - x1 : 0;
    const int dy = m->hy < b.y ? b.y - m->hy : m->hy > y1 ? m->hy - y1 : 0;
    return dx * dx + dy * dy <= r * r;
}

bool fp_label(const fp_mark_t *m, int n, int i, int w, int h, fp_box_t in, const fp_box_t *taken, int nt, fp_box_t *out)
{
    const int r = fp_radius(m[i].kind, m[i].pin), off = r + 3, hx = m[i].hx, hy = m[i].hy;
    const int right = hx + off, left = hx - off - w + 1, over = hy - off - h + 1, under = hy + off, mid = hy - h / 2;
    const bool west = hx < m[i].x;                /* its head leans left: that side first */
    const int a = west ? left : right, b = west ? right : left;
    const int at[12][2] = {
        { a, mid }, { a, mid - 6 }, { a, mid + 6 }, { b, mid }, { b, mid - 6 }, { b, mid + 6 },
        { hx - w / 2, over }, { hx - r, over }, { hx + r - w + 1, over },
        { hx - w / 2, under }, { hx - r, under }, { hx + r - w + 1, under },
    };
    for (int k = 0; k < 12; ++k) {
        const fp_box_t q = { at[k][0], at[k][1], w, h };
        if (q.x < in.x || q.y < in.y || q.x + w > in.x + in.w || q.y + h > in.y + in.h) continue;
        bool ok = true;
        for (int j = 0; j < nt && ok; ++j) ok = !meet(q, taken[j]);
        for (int j = 0; j < n && ok; ++j) ok = (j == i || !head_in(&m[j], q)) && !line_in(&m[j], q);
        if (!ok) continue;
        *out = q;
        return true;
    }
    return false;
}
