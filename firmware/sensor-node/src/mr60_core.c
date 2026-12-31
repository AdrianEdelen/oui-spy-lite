/*
 * mr60_core.c - the Seeed MR60BHA2 radar's UART frames (mr60_core.h).
 */
#include "mr60_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MR60_DOP_MS   0.1728f   /* one Doppler step, m/s (Seeed's RANGE_STEP 17.28 cm/s) */

static uint8_t cksum(const uint8_t *d, size_t n)
{
    uint8_t x = 0;
    for (size_t i = 0; i < n; i++) x ^= d[i];
    return (uint8_t)~x;
}

static uint32_t u32le(const uint8_t *d)
{
    return (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24;
}

static float f32le(const uint8_t *d)
{
    uint32_t u = u32le(d);
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

/* A number fit to print: not NaN, not infinite, within lo..hi. */
static int fit(float v, float lo, float hi) { return v == v && v >= lo && v <= hi; }

/* The gap since the last of its kind (at: when that came; 0 none) into its pace: smoothed over its last
 * few; none (the same moment) or one of cap or more (a pause: nobody there, its wires out) leaves it be. */
static void pace(uint32_t *every, uint32_t at, uint32_t now, uint32_t cap)
{
    if (!at) return;
    uint32_t gap = now - at;
    if (!gap || gap >= cap) return;
    *every = *every ? (*every * 3 + gap + 2) / 4 : gap;
}

/* Fresh for MR60_PACE_GAPS of its gaps, MR60_PACE_MIN_MS at least, cap at most (cap: its pace not known). */
static uint32_t paced(uint32_t every, uint32_t cap)
{
    if (!every) return cap;
    uint32_t w = every * MR60_PACE_GAPS;
    if (w < MR60_PACE_MIN_MS) w = MR60_PACE_MIN_MS;
    return w < cap ? w : cap;
}

uint32_t mr60_fresh_tg_ms(const mr60_t *m) { return paced(m->tg_every, MR60_TG_FRESH_MS); }
uint32_t mr60_fresh_dist_ms(const mr60_t *m) { return paced(m->dist_every, MR60_DIST_FRESH_MS); }

void mr60_init(mr60_t *m)
{
    memset(m, 0, sizeof *m);
    m->pres = -1;
    m->gate_m = MR60_GATE_RANGE_M;
    m->gate_ms = MR60_GATE_CONFIRM_MS;
    m->ax = m->ay = m->ar = NAN;
}

void mr60_set_gate(mr60_t *m, float range_m, uint32_t confirm_ms)
{
    m->gate_m = fit(range_m, 0.5f, 100) ? range_m : MR60_GATE_RANGE_M;
    m->gate_ms = confirm_ms <= 30000 ? confirm_ms : MR60_GATE_CONFIRM_MS;
}

/* The gate keeps to a range (one short of all it sees). */
static int ranged(const mr60_t *m) { return m->gate_m < MR60_RANGE_M; }

/* Someone placed r metres out (r < 0: within it however far, a vital sign), now. */
static void placed(mr60_t *m, float r, uint32_t now)
{
    if (!ranged(m) || r <= m->gate_m) {
        m->t_near = now;
        m->t_far = 0;
    } else if (!m->t_far) {
        m->t_far = now;
    }
}

static void nobody(mr60_t *m)
{
    m->hr = m->br = m->dist = 0;
    m->n = m->kept = 0;
}

static int fresh(uint32_t at, uint32_t now, uint32_t ms) { return at && now - at <= ms; }

/* ------------------------------------------------------------------ the agreement (mr60_core.h) */
#define MR60_PI 3.14159265f

static int warm(const mr60_t *m, uint32_t now) { return !m->t_up || now - m->t_up < MR60_WARM_MS; }

/* Where a person can be: in front of it, inside its cone and its reach, not on its face. */
static int believable(float x, float y)
{
    if (!(y > 0) || !fit(x, -20, 20)) return 0;
    float r = sqrtf(x * x + y * y);
    if (r < MR60_NEAR_M || r > MR60_REACH_M) return 0;
    return fabsf(atan2f(x, y)) <= MR60_CONE_DEG * MR60_PI / 180.0f;
}

/* A straight fit of placings in a ring (oldest first from head - np), those within MR60_FIT_MS of the
 * newest (at tl) and not late (read in one go with another: when they came is not known): how many, over
 * how long (s), the speed (m/s) and its standard error, where the fit puts the newest (2D; ys NULL: one
 * number, a distance, in x). 0 with fewer than two over no time. */
typedef struct {
    int n;
    float span, vx, vy, speed, se, sigma, x, y;
} mr60_fit_t;

static int fit_ring(const float *xs, const float *ys, const uint32_t *ts, const uint8_t *late, int np, int head, uint32_t tl,
                    mr60_fit_t *f)
{
    float t[MR60_TRK_PTS], x[MR60_TRK_PTS], y[MR60_TRK_PTS];
    int n = 0;
    for (int k = 0; k < np; k++) {
        int i = (head - np + k + 2 * MR60_TRK_PTS) % MR60_TRK_PTS;
        uint32_t age = tl - ts[i];
        if (age > MR60_FIT_MS || late[i]) continue;
        t[n] = -(float)age / 1000.0f;
        x[n] = xs[i];
        y[n] = ys ? ys[i] : 0.0f;
        n++;
    }
    memset(f, 0, sizeof *f);
    f->n = n;
    if (n < 2) return 0;
    float tm = 0, xm = 0, ym = 0;
    for (int k = 0; k < n; k++) tm += t[k], xm += x[k], ym += y[k];
    tm /= n, xm /= n, ym /= n;
    float stt = 0, stx = 0, sty = 0;
    for (int k = 0; k < n; k++) {
        float d = t[k] - tm;
        stt += d * d, stx += d * (x[k] - xm), sty += d * (y[k] - ym);
    }
    if (stt <= 1e-9f) return 0;
    f->vx = stx / stt;
    f->vy = ys ? sty / stt : 0.0f;
    float rr = 0;
    for (int k = 0; k < n; k++) {
        float ex = x[k] - (xm + f->vx * (t[k] - tm)), ey = y[k] - (ym + f->vy * (t[k] - tm));
        rr += ex * ex + (ys ? ey * ey : 0.0f);
    }
    int dof = (ys ? 2 : 1) * (n - 2);
    float sigma = dof > 0 ? sqrtf(rr / (float)dof) : 0.0f;
    if (sigma < MR60_FIT_SIGMA_M) sigma = MR60_FIT_SIGMA_M;
    f->sigma = sigma;
    f->se = sigma / sqrtf(stt);
    f->speed = sqrtf(f->vx * f->vx + f->vy * f->vy);
    f->span = -t[0];
    f->x = xm - f->vx * tm;
    f->y = ym - f->vy * tm;
    return 1;
}

/* Their fit moved like a person (MOVED, mr60_core.h): enough placings over long enough, far enough at a
 * walker's speed, clear of its own scatter; with Doppler (dop non-NULL), no more of it than that explains. */
static int walk_of(const mr60_fit_t *f, const float *dop, const uint32_t *ts, int np, int head, uint32_t tl)
{
    if (f->n < MR60_FIT_N || f->span * 1000.0f < (float)MR60_FIT_MIN_MS) return 0;
    if (f->sigma > MR60_FIT_SCATTER_M) return 0;
    if (f->speed < MR60_WALK_MIN || f->speed > MR60_SPEED_MAX) return 0;
    if (f->speed * f->span < MR60_MOVE_M) return 0;
    if (f->speed < MR60_FIT_T * f->se) return 0;
    if (!dop) return 1;
    float r = sqrtf(f->x * f->x + f->y * f->y);
    float vr = r > 0.05f ? fabsf(f->vx * f->x + f->vy * f->y) / r : f->speed;
    int over = 0, n = 0;
    for (int k = 0; k < np; k++) {
        int i = (head - np + k + 2 * MR60_TRK_PTS) % MR60_TRK_PTS;
        if (tl - ts[i] > MR60_FIT_MS) continue;
        n++;
        if (fabsf(dop[i]) > 2.0f * vr + MR60_DOP_SLACK) over++;
    }
    return over * 3 <= n;
}

/* The last placing of a track. */
static void trk_last(const mr60_trk_t *k, float *x, float *y, float *v)
{
    int i = (k->head + MR60_TRK_PTS - 1) % MR60_TRK_PTS;
    *x = k->px[i], *y = k->py[i];
    if (v) *v = k->pv[i];
}

static int human_live(const mr60_t *m, uint32_t now)
{
    for (int i = 0; i < MR60_TRK_MAX; i++)
        if (m->trk[i].used && m->trk[i].human && now - m->trk[i].t <= MR60_TRK_GAP_MS) return 1;
    return 0;
}

/* Something that agrees, at now, at (x, y) (NAN: only a range r): the newest, for mr60_agree. */
static void evidence(mr60_t *m, uint8_t how, float x, float y, float r, uint32_t now)
{
    m->ev_how = how;
    m->ev_x = x, m->ev_y = y, m->ev_r = r;
    m->t_ev = now;
}

/* The agreed person placed at (x, y) or range r, now: held, and where they are. */
static void hold(mr60_t *m, float x, float y, float r, uint32_t now)
{
    m->t_sup = now;
    m->ax = x, m->ay = y, m->ar = r;
    m->t_anchor = now;
}

/* Where an agreed person was, still within MR60_SAME_M (a range alone against a range). */
static int same_place(const mr60_t *m, float x, float y, float r, uint32_t now)
{
    if (!m->t_anchor || now - m->t_anchor > MR60_RESUME_MS || isnan(m->ar)) return 0;
    if (!isnan(x) && !isnan(m->ax)) {
        float dx = x - m->ax, dy = y - m->ay;
        return dx * dx + dy * dy <= MR60_SAME_M * MR60_SAME_M;
    }
    return fabsf(r - m->ar) <= MR60_SAME_M;
}

/* Track k placed in share (or more) of the people frames over the last win ms (since it began, if
 * later); near, only its placings near where it was going count. */
static int dense(const mr60_t *m, const mr60_trk_t *k, uint32_t now, float share, uint32_t win, int near)
{
    int mine = 0, all = 0, have = 0;
    uint32_t from = now - k->t0 < win ? k->t0 : now - win, seen = 0;
    for (int j = 0; j < k->np; j++) {   /* by moments, as its frames are counted (follow) */
        int i = (k->head - k->np + j + 2 * MR60_TRK_PTS) % MR60_TRK_PTS;
        if ((int32_t)(k->pt[i] - from) < 0 || (near && !k->pc[i])) continue;
        if (have && k->pt[i] == seen) continue;
        mine++;
        seen = k->pt[i], have = 1;
    }
    for (int j = 0; j < m->tgn; j++) {
        int i = (m->tghead - m->tgn + j + 2 * MR60_TRK_PTS) % MR60_TRK_PTS;
        if ((int32_t)(m->tgf[i] - from) >= 0 && (int32_t)(now - m->tgf[i]) >= 0) all++;
    }
    return all > 0 && (float)mine >= share * (float)all;
}

/* Track k holds still with a quiet Doppler: its last placings over its fit, enough of them, nearly all
 * at MR60_VIT_STILL or less, and its fit still. */
static int quiet(const mr60_trk_t *k, const mr60_fit_t *f, uint32_t now)
{
    if (f->n < MR60_FIT_N || f->speed >= MR60_FAN_SPEED) return 0;
    int n = 0, loud = 0;
    for (int j = 0; j < k->np; j++) {
        int i = (k->head - k->np + j + 2 * MR60_TRK_PTS) % MR60_TRK_PTS;
        if (now - k->pt[i] > MR60_FIT_MS) continue;
        n++;
        if (fabsf(k->pv[i]) > MR60_VIT_STILL) loud++;
    }
    return n >= MR60_FIT_N && (float)loud <= MR60_VIT_QUIET * (float)n;
}

/* A placing taken into track k at now: the fan check, then whether it moved like a person; a person
 * that agrees is held there (and placed, for the gate); one close and quiet counts for the vitals. */
static void trk_put(mr60_t *m, mr60_trk_t *k, float x, float y, float v, uint32_t now)
{
    int near = 1;
    if (!k->np) {
        k->sx = x, k->sy = y, k->ux = k->uy = 0;
    } else {   /* smoothed: where it would be now, moved toward this placing */
        uint32_t since = now - k->t < MR60_TRK_DT_MS ? now - k->t : MR60_TRK_DT_MS;
        float dt = (float)since / 1000.0f;
        float px = k->sx + k->ux * dt, py = k->sy + k->uy * dt, rx = x - px, ry = y - py;
        near = rx * rx + ry * ry <= MR60_HOLD_NEAR_M * MR60_HOLD_NEAR_M;
        k->sx = px + MR60_TRK_A * rx, k->sy = py + MR60_TRK_A * ry;
        /* its way only once time has passed: frames read in one go after the loop was held up are one
         * instant, and no speed can be had from them */
        if (since >= 20) {
            k->ux += MR60_TRK_B * rx / dt, k->uy += MR60_TRK_B * ry / dt;
            float u = sqrtf(k->ux * k->ux + k->uy * k->uy);
            if (u > MR60_SPEED_MAX) k->ux *= MR60_SPEED_MAX / u, k->uy *= MR60_SPEED_MAX / u;
        }
    }
    /* read in one go with its last placing (the kit's loop held up, its frames waiting, all read at one
     * moment): when either came is not known, so neither times a walk; each still places them */
    int late = k->np && now == k->t;
    if (late) k->late[(k->head + MR60_TRK_PTS - 1) % MR60_TRK_PTS] = 1;
    k->px[k->head] = x, k->py[k->head] = y, k->pv[k->head] = v, k->pt[k->head] = now;
    k->pc[k->head] = (uint8_t)near;
    k->late[k->head] = (uint8_t)late;
    k->head = (uint8_t)((k->head + 1) % MR60_TRK_PTS);
    if (k->np < MR60_TRK_PTS) k->np++;
    if (!k->has_o && k->np >= MR60_FIT_N) {   /* where it began: the mean of its first placings */
        float mx = 0, my = 0;
        for (int j = 0; j < k->np; j++) mx += k->px[j], my += k->py[j];
        k->ox = mx / k->np, k->oy = my / k->np;
        k->has_o = 1;
    }
    k->t = now;
    mr60_fit_t f;
    int fitted = fit_ring(k->px, k->py, k->pt, k->late, k->np, k->head, now, &f) && f.n >= MR60_FIT_N;
    /* a fan: still, its Doppler high, four placings of five, MR60_FAN_MS on end */
    if (fitted && f.speed < MR60_FAN_SPEED) {
        if (!k->t_fan) k->t_fan = now, k->fan_n = k->fan_hit = 0;
        k->fan_n++;
        if (fabsf(v) >= MR60_FAN_DOP) k->fan_hit++;
        if (now - k->t_fan >= MR60_FAN_MS) {
            if (k->fan_hit * 5 >= k->fan_n * 4) {
                m->n_fan++;
                k->human = 0;
                k->how = MR60_OK_NONE;
            }
            k->t_fan = now, k->fan_n = k->fan_hit = 0;
        }
    } else if (fitted) {
        k->t_fan = 0, k->fan_n = k->fan_hit = 0;
    }
    float gone = k->has_o ? hypotf(k->sx - k->ox, k->sy - k->oy) : 0.0f;
    if (fitted && gone >= MR60_MOVE_M && walk_of(&f, k->pv, k->pt, k->np, k->head, now) &&
        dense(m, k, now, MR60_DENSE, MR60_FIT_MS, 0) && dense(m, k, now, MR60_WALK_NEAR, MR60_FIT_MS, 1)) {
        if (k->walk_n < 255) k->walk_n++;
    } else {
        k->walk_n = 0;
    }
    if (!k->human && k->walk_n >= MR60_WALK_K) {
        k->human = 1;
        k->how = MR60_OK_MOVED;
    }
    /* begun where an agreed person was: them, once placed there as densely as a walk */
    if (!k->human && k->same && k->np >= MR60_FIT_N && dense(m, k, now, MR60_DENSE, MR60_FIT_MS, 0) &&
        same_place(m, k->sx, k->sy, sqrtf(k->sx * k->sx + k->sy * k->sy), now)) {
        k->human = 1;
        k->how = MR60_OK_SAME;
    }
    float r0 = sqrtf(x * x + y * y);
    if (fitted && r0 >= MR60_VIT_NEAR_LO && r0 <= MR60_VIT_NEAR_HI && quiet(k, &f, now))
        m->t_vnear = now, m->vn_x = x, m->vn_y = y, m->vn_r = r0, m->vn_k = (uint8_t)(k - m->trk + 1);
    if (k->human && near && dense(m, k, now, MR60_HOLD_DENSE, MR60_HOLD_WIN_MS, 1)) {
        float r = sqrtf(x * x + y * y);
        m->a_still = (uint8_t)(fitted && f.speed < MR60_FAN_SPEED);
        evidence(m, k->how, x, y, r, now);
        if (m->t_ok) hold(m, x, y, r, now);
        placed(m, r, now);
    }
}

/* A people frame's placings (tx, ty, tv: kept of them) into the tracks: each to the track it carries on
 * (nearest pairs first, a step a person could take since), the rest new tracks; a new one where an agreed
 * person was a moment ago, with none of them followed now, is them (SAME). Their placings close and still
 * count for the vitals. */
static void follow(mr60_t *m, uint32_t now)
{
    /* the moments its people frames came (frames read in one go, after the kit's loop was held up, are
     * one moment: a track is placed in it or not) */
    if (!m->tgn || m->tgf[(m->tghead + MR60_TRK_PTS - 1) % MR60_TRK_PTS] != now) {
        m->tgf[m->tghead] = now;
        m->tghead = (uint8_t)((m->tghead + 1) % MR60_TRK_PTS);
        if (m->tgn < MR60_TRK_PTS) m->tgn++;
    }
    int ok[MR60_TG_MAX], nb = 0;
    for (int i = 0; i < m->kept && i < MR60_TG_MAX; i++)
        if (believable(m->tx[i], m->ty[i])) ok[nb++] = i;
    for (int i = 0; i < MR60_TRK_MAX; i++)
        if (m->trk[i].used && now - m->trk[i].t > MR60_TRK_GAP_MS) m->trk[i].used = 0;
    int live = human_live(m, now);
    uint8_t tk[MR60_TRK_MAX] = {0}, pk[MR60_TG_MAX] = {0};
    for (;;) {
        int bt = -1, bp = -1;
        float bd = 1e9f;
        for (int i = 0; i < MR60_TRK_MAX; i++) {
            const mr60_trk_t *k = &m->trk[i];
            if (!k->used || tk[i]) continue;
            uint32_t since = now - k->t < MR60_TRK_DT_MS ? now - k->t : MR60_TRK_DT_MS;
            float lx = k->sx + k->ux * (float)since / 1000.0f, ly = k->sy + k->uy * (float)since / 1000.0f;
            float gate = MR60_STEP_M + MR60_SPEED_MAX * (float)since / 1000.0f;
            for (int j = 0; j < nb; j++) {
                if (pk[j]) continue;
                float dx = m->tx[ok[j]] - lx, dy = m->ty[ok[j]] - ly, d = sqrtf(dx * dx + dy * dy);
                if (d <= gate && d < bd) bd = d, bt = i, bp = j;
            }
        }
        if (bt < 0) break;
        tk[bt] = pk[bp] = 1;
        trk_put(m, &m->trk[bt], m->tx[ok[bp]], m->ty[ok[bp]], m->tv[ok[bp]], now);
    }
    for (int j = 0; j < nb; j++) {
        if (pk[j]) continue;
        int slot = -1;
        for (int i = 0; i < MR60_TRK_MAX && slot < 0; i++)
            if (!m->trk[i].used) slot = i;
        for (int pass = 0; pass < 2 && slot < 0; pass++) {   /* the longest unplaced: one that does not agree first */
            uint32_t oldest = 0;
            for (int i = 0; i < MR60_TRK_MAX; i++) {
                if (tk[i] || (pass == 0 && m->trk[i].human)) continue;
                uint32_t age = now - m->trk[i].t;
                if (slot < 0 || age > oldest) oldest = age, slot = i;
            }
        }
        if (slot < 0) break;
        mr60_trk_t *k = &m->trk[slot];
        memset(k, 0, sizeof *k);
        k->used = 1;
        k->t0 = now;
        tk[slot] = 1;
        float x = m->tx[ok[j]], y = m->ty[ok[j]];
        k->same = (uint8_t)(!live && same_place(m, x, y, sqrtf(x * x + y * y), now));
        trk_put(m, k, x, y, m->tv[ok[j]], now);
    }
    /* two on one spot are one person: the one that agrees kept, else the first */
    for (int i = 0; i < MR60_TRK_MAX; i++) {
        for (int j = i + 1; j < MR60_TRK_MAX && m->trk[i].used; j++) {
            mr60_trk_t *a = &m->trk[i], *b = &m->trk[j];
            if (!b->used) continue;
            float dx = a->sx - b->sx, dy = a->sy - b->sy;
            if (dx * dx + dy * dy > MR60_STEP_M * MR60_STEP_M) continue;
            int drop_a = (!a->human && b->human) || (a->human == b->human && (int32_t)(a->t0 - b->t0) > 0);
            (drop_a ? a : b)->used = 0;
        }
    }
}

/* A distance (metres) while it sends no people frames: fit as a track's placings (MOVED), the same place
 * as an agreed person (SAME); and close by, for the vitals. With people frames, the distance only holds
 * a person it agrees with (mr60_distance). */
static void reach(mr60_t *m, float d, uint32_t now)
{
    if (fresh(m->t_tg, now, mr60_fresh_tg_ms(m))) {   /* its people frames place them */
        /* but it may stop placing someone who holds still: last placed still, its distance at their
         * range holds them where they were (never moves them, never agrees anyone) */
        if (m->t_ok && m->a_still && !isnan(m->ar) && fabsf(d - m->ar) <= MR60_STILL_M) {
            m->t_sup = m->t_anchor = now;
            placed(m, d, now);
        }
        return;
    }
    if (d >= MR60_VIT_NEAR_LO && d <= MR60_VIT_NEAR_HI) m->t_vnear = now, m->vn_x = m->vn_y = NAN, m->vn_r = d, m->vn_k = 0;
    int late = m->dn && now == m->dt[(m->dhead + MR60_TRK_PTS - 1) % MR60_TRK_PTS];   /* as a track's */
    if (late) m->dl[(m->dhead + MR60_TRK_PTS - 1) % MR60_TRK_PTS] = 1;
    m->dd[m->dhead] = d, m->dt[m->dhead] = now, m->dl[m->dhead] = (uint8_t)late;
    m->dhead = (uint8_t)((m->dhead + 1) % MR60_TRK_PTS);
    if (m->dn < MR60_TRK_PTS) m->dn++;
    if (same_place(m, NAN, NAN, d, now) && (m->t_ok || !human_live(m, now))) {
        /* the same person: their bearing kept, their range as it says now; back after it lost them,
         * MR60_FIT_N in a row there */
        float x = m->ax, y = m->ay;
        if (!isnan(x) && m->ar > 0.05f) x *= d / m->ar, y *= d / m->ar;
        if (m->d_same < 255) m->d_same++;
        if (m->t_ok || m->d_same >= MR60_FIT_N) evidence(m, MR60_OK_SAME, x, y, d, now);
        if (m->t_ok) hold(m, x, y, d, now);
        placed(m, d, now);
        return;
    }
    m->d_same = 0;
    mr60_fit_t f;
    if (fit_ring(m->dd, NULL, m->dt, m->dl, m->dn, m->dhead, now, &f) && walk_of(&f, NULL, m->dt, m->dn, m->dhead, now)) {
        evidence(m, MR60_OK_MOVED, NAN, NAN, d, now);
        if (m->t_ok) hold(m, NAN, NAN, d, now);
        placed(m, d, now);
    }
}

/* A heart rate (heart) or breathing rate read now: counted while each stays in a person's range without
 * a jump; an agreed person close by is held by them. */
static void vital(mr60_t *m, int heart, float v, uint32_t now)
{
    uint8_t *n = heart ? &m->n_hr : &m->n_br;
    float *last = heart ? &m->vit_hr : &m->vit_br;
    float lo = heart ? MR60_HR_LO : MR60_BR_LO, hi = heart ? MR60_HR_HI : MR60_BR_HI;
    float jump = heart ? MR60_HR_JUMP : MR60_BR_JUMP;
    if (!(v >= lo && v <= hi)) {
        *n = 0;
        return;
    }
    if (*n && fabsf(v - *last) > jump) *n = 0;
    if (*n < 255) (*n)++;
    *last = v;
    /* last placed still close by: their vitals hold them, where they were (for the gate too: a reading
     * places nobody else, so a fan's beat by it never brings someone far off within the gate's range) */
    if (m->t_ok && m->a_still && !isnan(m->ar) && m->ar <= MR60_VIT_NEAR_HI && now - m->t_anchor <= MR60_RESUME_MS) {
        hold(m, m->ax, m->ay, m->ar, now);
        placed(m, m->ar, now);
    }
    if (m->n_hr >= MR60_VIT_N && m->n_br >= MR60_VIT_N && m->vit_hr >= 2.0f * m->vit_br && m->t_vnear &&
        now - m->t_vnear <= MR60_LOSE_MS)
        evidence(m, MR60_OK_VITALS, m->vn_x, m->vn_y, m->vn_r, now);
}

/* A new run of "someone" (its word, after nobody past the hold): agreed afresh. */
static void new_run(mr60_t *m, uint32_t now)
{
    if (m->t_run && !m->run_ok) m->n_unagreed++;
    /* the person agreed in the last run, placed within MR60_LOSE_MS: still them (its "nobody" ran past its
     * hold while they sat still); else agreed afresh */
    int same = m->t_ok && (int32_t)(now - m->t_sup) < (int32_t)MR60_LOSE_MS;
    m->t_run = now;
    m->t_ev = m->t_vnear = 0;
    m->vn_k = 0;
    if (!same) m->t_ok = 0, m->ok_how = MR60_OK_NONE, m->t_near = m->t_far = 0, m->a_still = 0;   /* (the gate's placings kept for them) */
    m->run_ok = (uint8_t)same;
    m->n_hr = m->n_br = 0;
    m->dn = m->dhead = m->d_same = 0;
}

/* Its frames started again (the first, or the first after MR60_LOST_MS silent): warm, its old word and
 * everything it placed dropped. */
static void restart(mr60_t *m, uint32_t now)
{
    if (m->t_run && !m->run_ok) m->n_unagreed++;
    m->t_up = now;
    m->pres = -1;
    m->t_pres_on = 0;
    m->t_run = m->t_ok = m->t_ev = m->t_vnear = m->t_sup = 0;
    m->run_ok = m->a_still = m->vn_k = 0;
    m->ok_how = MR60_OK_NONE;
    m->n_hr = m->n_br = 0;
    m->dn = m->dhead = m->d_same = 0;
    memset(m->trk, 0, sizeof m->trk);
    m->tgn = m->tghead = 0;
    m->t_anchor = 0;   /* nobody comes back from before it: agreed afresh */
    m->ax = m->ay = m->ar = NAN;
    nobody(m);
}

/* After each frame: an agreed person not placed for MR60_LOSE_MS let go; else, its word held
 * MR60_AGREE_MS and something agreeing placed lately (mr60_core.h), the run agrees. */
static void agree(mr60_t *m, uint32_t now)
{
    if (warm(m, now) || m->pres != 1 || !m->t_run) return;
    if (m->t_ok && now - m->t_sup >= MR60_LOSE_MS) {
        m->t_ok = 0;
        m->n_lose++;
    }
    if (m->t_ok || now - m->t_run < MR60_AGREE_MS) return;
    if (!m->t_ev || now - m->t_ev > MR60_PACE_MIN_MS) return;
    if (m->ev_how == MR60_OK_VITALS && now - m->t_run < MR60_VIT_HOLD_MS) return;
    m->t_ok = now;
    m->ok_how = m->ev_how;
    m->run_ok = 1;
    if (m->ok_how < 4) m->n_ok[m->ok_how]++;
    hold(m, m->ev_x, m->ev_y, m->ev_r, now);
    if (!isnan(m->ev_r)) placed(m, m->ev_r, now);   /* where they agreed, for the gate */
    if (m->ok_how == MR60_OK_VITALS) {   /* the still track their vitals were read at is theirs: it holds them */
        mr60_trk_t *k = m->vn_k ? &m->trk[m->vn_k - 1] : NULL;
        if (k && k->used && now - k->t <= MR60_TRK_GAP_MS) k->human = 1, k->how = MR60_OK_VITALS;
        m->a_still = 1;
    }
}

static void take(mr60_t *m, uint16_t type, const uint8_t *d, uint16_t len, uint32_t now)
{
    uint32_t t = now ? now : 1;
    /* its first frame, or its first after a silence (wires, its own restart): warm again, nothing it
     * said before kept */
    if (!m->t_any || (int32_t)(t - m->t_any) >= (int32_t)MR60_LOST_MS) {
        if (m->t_any) m->n_lost++;
        restart(m, t);
    }
    m->t_any = t;
    /* warm no longer and its word "someone" with no run yet (it said so while warm): the run starts */
    if (!warm(m, t) && m->pres == 1 && !m->t_run) new_run(m, t);
    if (type == MR60_T_PRESENCE) {
        if (len < 1) return;
        int8_t was = m->pres;
        /* a u16 as Seeed's ESPHome component reads it (either byte set: someone) */
        m->pres_raw = (uint16_t)(d[0] | (len >= 2 ? d[1] << 8 : 0));
        m->pres = m->pres_raw ? 1 : 0;
        m->t_pres = t;
        if (m->pres) {
            /* a new run of "someone" when the last one ended: it said nobody (or nothing yet), and no
             * "someone" for MR60_PRES_HOLD_MS; none while warm */
            if (!warm(m, t) && (!m->t_run || (was != 1 && (!m->t_pres_on || t - m->t_pres_on >= MR60_PRES_HOLD_MS))))
                new_run(m, t);
            m->t_pres_on = t;
            m->pres_on++;
        } else {
            m->pres_off++;
            nobody(m);
        }
        agree(m, t);
        return;
    }
    if (type == MR60_T_FIRMWARE) {
        if (len >= 4) m->fw = u32le(d);
        return;
    }
    /* nobody there: Seeed's component takes nothing else. Its people are followed whatever it says (it
     * places someone walking in before it says so: their walk is known by the time it does) */
    if (m->pres == 0 && type != MR60_T_TARGETS) return;
    /* what else agrees only counts while it says someone, warm no longer, in a run */
    int count = m->pres == 1 && m->t_run && !warm(m, t);
    switch (type) {
    case MR60_T_BREATH:
        if (len >= 4 && u32le(d)) {
            float v = f32le(d);
            if (fit(v, 1, 80)) {
                m->br = v;
                m->t_br = t;
                if (count) vital(m, 0, v, t);
            }
        }
        break;
    case MR60_T_HEART:
        if (len >= 4 && u32le(d)) {
            float v = f32le(d);
            if (fit(v, 20, 250)) {
                m->hr = v;
                m->t_hr = t;
                if (count) vital(m, 1, v, t);
            }
        }
        break;
    case MR60_T_DISTANCE:
        if (len >= 8 && u32le(d)) {
            float cm = f32le(d + 4);
            if (fit(cm, 0.5f, 2000)) {
                pace(&m->dist_every, m->t_dist, t, MR60_DIST_FRESH_MS);
                m->dist = cm / 100.0f;
                m->t_dist = t;
                if (count) reach(m, m->dist, t);
            }
        }
        break;
    case MR60_T_TARGETS: {
        if (len < 4) break;
        uint32_t cnt = u32le(d);
        uint32_t room = (uint32_t)(len - 4) / 16;
        if (cnt > room) cnt = room;   /* a count the frame cannot hold: what it holds */
        m->n = (uint8_t)(cnt > 255 ? 255 : cnt);
        m->kept = 0;
        for (uint32_t i = 0; i < cnt && m->kept < MR60_TG_MAX; i++) {
            const uint8_t *p = d + 4 + 16 * i;
            float x = f32le(p), y = f32le(p + 4);
            int32_t dop = (int32_t)u32le(p + 8);
            if (!fit(x, -20, 20) || !fit(y, -20, 20)) continue;
            m->tx[m->kept] = x;
            m->ty[m->kept] = y;
            m->tv[m->kept] = (float)dop * MR60_DOP_MS;
            m->kept++;
        }
        pace(&m->tg_every, m->t_tg, t, MR60_TG_FRESH_MS);
        m->t_tg = t;
        if (!warm(m, t)) follow(m, t);
        break;
    }
    case MR60_T_PHASES:
        if (len >= 12) {
            m->phase[0] = f32le(d);
            m->phase[1] = f32le(d + 4);
            m->phase[2] = f32le(d + 8);
        }
        break;
    default:
        break;
    }
    agree(m, t);
}

uint16_t mr60_feed(mr60_t *m, uint8_t b, uint32_t now)
{
    if (m->at == 0) {
        if (b != 0x01) { m->skipped++; return 0; }
        m->buf[m->at++] = b;
        return 0;
    }
    m->buf[m->at++] = b;
    if (m->at == 8) {
        if (cksum(m->buf, 7) != m->buf[7]) {
            m->bad++;
            /* a false start: look again from the byte after it */
            uint8_t keep[7];
            memcpy(keep, m->buf + 1, 7);
            m->at = 0;
            for (int i = 0; i < 7; i++) mr60_feed(m, keep[i], now);
            return 0;
        }
        m->len = (uint16_t)(m->buf[3] << 8 | m->buf[4]);
        if (m->len > MR60_DATA_MAX) {
            m->bad++;
            m->at = 0;
            return 0;
        }
        return 0;
    }
    if (m->at < 8 || m->at < 8u + m->len + 1u) return 0;
    /* the whole frame is here */
    uint16_t type = (uint16_t)(m->buf[5] << 8 | m->buf[6]);
    uint16_t len = m->len;
    m->at = 0;
    if (cksum(m->buf + 8, len) != m->buf[8 + len]) {
        m->bad++;
        return 0;
    }
    m->frames++;
    m->last_type = type;
    m->by_kind[mr60_kind(type)]++;
    if (type == MR60_T_TARGETS) {   /* the gaps between its people frames, for the console */
        uint32_t t = now ? now : 1;
        if (m->t_tgf) {
            uint32_t gap = t - m->t_tgf;
            m->gap_sum += gap;
            m->gap_n++;
            if (gap > m->gap_max) m->gap_max = gap;
        }
        m->t_tgf = t;
    }
    take(m, type, m->buf + 8, len, now);
    return type ? type : 0xFFFE;
}

int mr60_kind(uint16_t type)
{
    switch (type) {
    case MR60_T_PRESENCE: return 0;
    case MR60_T_BREATH: return 1;
    case MR60_T_HEART: return 2;
    case MR60_T_DISTANCE: return 3;
    case MR60_T_TARGETS: return 4;
    case MR60_T_CLOUD: return 5;
    case MR60_T_PHASES: return 6;
    case MR60_T_FIRMWARE: return 7;
    default: return 8;
    }
}

const char *mr60_kind_name(int kind)
{
    static const char *const names[MR60_KINDS] = { "pres", "br", "hr", "dist", "tg", "cloud", "phase", "fw", "other" };
    return kind >= 0 && kind < MR60_KINDS ? names[kind] : "other";
}

void mr60_gaps(mr60_t *m, uint32_t *mean_ms, uint32_t *max_ms, uint32_t *n)
{
    *n = m->gap_n;
    *mean_ms = m->gap_n ? (m->gap_sum + m->gap_n / 2) / m->gap_n : 0;
    *max_ms = m->gap_max;
    m->gap_sum = m->gap_n = m->gap_max = 0;
}

int mr60_present(const mr60_t *m, uint32_t now)
{
    if (!m->t_any || (int32_t)(now - m->t_any) >= (int32_t)MR60_QUIET_MS) return 0;   /* nothing from it: never its old word */
    if ((int32_t)(now - m->t_up) < (int32_t)MR60_WARM_MS) return 0;                  /* its first seconds: nothing */
    /* someone there, held MR60_PRES_HOLD_MS past the radar's last "someone": on the bench it said
     * nobody for a second at a time with someone sitting still in front of it */
    int said = m->pres == 1 || (m->t_pres_on && now - m->t_pres_on < MR60_PRES_HOLD_MS);
    if (!said || !m->t_run || !m->t_ok) return 0;
    /* agreed, and placed lately: its word alone holds nobody */
    if ((int32_t)(now - m->t_sup) >= (int32_t)MR60_LOSE_MS) return 0;
    /* the gate: said for its time, and placed within its range in that time; only beyond it a while: gone */
    if (now - m->t_run < m->gate_ms) return 0;
    if (!ranged(m)) return 1;
    if (!m->t_near) return 0;
    if (m->t_far && now - m->t_far >= MR60_FAR_MS) return 0;
    return 1;
}

int mr60_people(const mr60_t *m, uint32_t now, float (*out)[3], int max)
{
    float p[MR60_TRK_MAX][4];
    int n = 0;
    if (!mr60_present(m, now)) return 0;   /* only while someone is there */
    if (!fresh(m->t_tg, now, mr60_fresh_tg_ms(m))) return 0;   /* as its people frames go, at its pace */
    for (int i = 0; i < MR60_TRK_MAX; i++) {
        const mr60_trk_t *k = &m->trk[i];
        /* those in its newest people frame (a person it lost a moment is not drawn twice) */
        if (!k->used || !k->human || k->t != m->t_tg) continue;
        float x, y, v;
        trk_last(k, &x, &y, &v);
        float r = sqrtf(x * x + y * y);
        int j = n++;
        while (j > 0 && p[j - 1][3] > r) {   /* the nearest first */
            memcpy(p[j], p[j - 1], sizeof p[j]);
            j--;
        }
        p[j][0] = x, p[j][1] = y, p[j][2] = v, p[j][3] = r;
    }
    if (n > max) n = max;
    for (int i = 0; i < n && out; i++) out[i][0] = p[i][0], out[i][1] = p[i][1], out[i][2] = p[i][2];
    return n;
}

float mr60_distance(const mr60_t *m, uint32_t now)
{
    float c[MR60_TRK_MAX + 1], best = NAN;
    int nc = 0;
    float pp[MR60_TRK_MAX][3];
    int np = mr60_people(m, now, pp, MR60_TRK_MAX);
    for (int i = 0; i < np; i++) c[nc++] = sqrtf(pp[i][0] * pp[i][0] + pp[i][1] * pp[i][1]);
    if (!isnan(m->ar) && fresh(m->t_anchor, now, mr60_fresh_dist_ms(m))) c[nc++] = m->ar;
    for (int i = 0; i < nc; i++)
        if (isnan(best) || c[i] < best) best = c[i];
    if (m->dist > 0 && fresh(m->t_dist, now, mr60_fresh_dist_ms(m)))
        for (int i = 0; i < nc; i++)
            if (fabsf(m->dist - c[i]) <= MR60_SAME_M + 0.15f) return m->dist;   /* its own, theirs */
    return best;
}

int mr60_gate_verb(const char *line, float *range_m, uint32_t *confirm_ms)
{
    if (!line || !range_m || !confirm_ms) return -1;
    while (*line == ' ') line++;
    if (strncmp(line, "gate", 4) || (line[4] && line[4] != ' ')) return 0;
    char *e;
    const char *p = line + 4;
    double m = strtod(p, &e);
    if (e == p || !(m >= 0.5 && m <= 6.0)) return -1;
    p = e;
    double s = strtod(p, &e);
    if (e == p || !(s >= 0 && s <= 30)) return -1;
    while (*e == ' ') e++;
    if (*e) return -1;
    *range_m = (float)m;
    *confirm_ms = (uint32_t)(s * 1000 + 0.5);
    return 1;
}

size_t mr60_text(const mr60_t *m, uint32_t now, int lux, char *out, size_t cap)
{
    if (!out || cap < 2) return 0;
    size_t w = 0;
#define PUT(...)                                                        \
    do {                                                                \
        int k = snprintf(out + w, cap - w, __VA_ARGS__);                \
        if (k < 0 || (size_t)k >= cap - w) { out[0] = 0; return 0; }   \
        w += (size_t)k;                                                 \
    } while (0)
    int hr = m->hr > 0 && fresh(m->t_hr, now, MR60_RATE_FRESH_MS);
    int br = m->br > 0 && fresh(m->t_br, now, MR60_RATE_FRESH_MS);
    int pres = mr60_present(m, now);
    PUT("\"kind\":\"radar\",\"pres\":%d", pres);
    if (pres) {
        float dist = mr60_distance(m, now);
        float pp[MR60_TRK_MAX][3];
        int np = mr60_people(m, now, pp, MR60_TRK_MAX);
        if (hr) PUT(",\"hr\":%.1f", (double)m->hr);
        if (br) PUT(",\"br\":%.1f", (double)m->br);
        if (!isnan(dist)) PUT(",\"dist\":%.2f", (double)dist);
        PUT(",\"n\":%d", np ? np : 1);
        if (np) {
            PUT(",\"tg\":[");
            for (int i = 0; i < np && i < MR60_TG_MAX; i++)
                PUT("%s[%.2f,%.2f,%.2f]", i ? "," : "", (double)pp[i][0], (double)pp[i][1], (double)pp[i][2]);
            PUT("]");
        }
    } else {
        PUT(",\"n\":0");
    }
    if (lux >= 0) PUT(",\"lux\":%d", lux);
    PUT(",\"fov\":%d,\"rng\":%.1f,\"vr\":%.1f", MR60_FOV_DEG, (double)MR60_RANGE_M, (double)MR60_VITALS_M);
#undef PUT
    return w;
}

void mr60_track(const mr60_t *m, uint32_t now, sense_track_t *t)
{
    int pres = mr60_present(m, now);
    float pp[MR60_TRK_MAX][3];
    int np = pres ? mr60_people(m, now, pp, MR60_TRK_MAX) : 0;
    t->pres = (int8_t)(pres ? 1 : 0);
    t->dist = pres ? mr60_distance(m, now) : NAN;
    t->n = pres ? (np ? np : 1) : 0;
    t->ntg = np > SENSE_TRACK_TG ? SENSE_TRACK_TG : np;
    for (int i = 0; i < SENSE_TRACK_TG; i++) {
        int on = i < t->ntg;
        t->tg[i][0] = on ? pp[i][0] : 0.0f;
        t->tg[i][1] = on ? pp[i][1] : 0.0f;
        t->tg[i][2] = on ? pp[i][2] : 0.0f;
    }
}

/* a and b apart by at least MR60_TRACK_MOVE_M, or one known and the other not */
static int moved(float a, float b)
{
    if (isnan(a) || isnan(b)) return isnan(a) != isnan(b);
    return fabsf(a - b) >= MR60_TRACK_MOVE_M;
}

int mr60_track_due(const sense_track_t *cur, const sense_track_t *last, uint32_t last_ms, uint32_t now)
{
    if (!cur) return 0;
    if (!last) return cur->pres > 0;                 /* the first: once someone is there */
    if (cur->pres != last->pres) return 1;           /* came or went: at once */
    if (cur->pres <= 0) return 0;                    /* nobody, as said: its SENSE frames say so on */
    uint32_t since = now - last_ms;
    if (since < MR60_TRACK_MIN_MS) return 0;
    if (since >= MR60_TRACK_KEEP_MS) return 1;
    if (cur->n != last->n || cur->ntg != last->ntg || moved(cur->dist, last->dist)) return 1;
    for (int i = 0; i < cur->ntg && i < SENSE_TRACK_TG; i++) {
        float dx = cur->tg[i][0] - last->tg[i][0], dy = cur->tg[i][1] - last->tg[i][1];
        if (dx * dx + dy * dy >= MR60_TRACK_MOVE_M * MR60_TRACK_MOVE_M) return 1;
    }
    return 0;
}

void mr60_grove(const mr60_t *m, uint32_t now, int lux, grove_radar_t *g)
{
    int hr = m->hr > 0 && fresh(m->t_hr, now, MR60_RATE_FRESH_MS);
    int br = m->br > 0 && fresh(m->t_br, now, MR60_RATE_FRESH_MS);
    int pres = mr60_present(m, now);
    float pp[MR60_TRK_MAX][3];
    int np = pres ? mr60_people(m, now, pp, MR60_TRK_MAX) : 0;
    g->pres = (int8_t)(pres ? 1 : 0);
    g->hr = pres && hr ? m->hr : NAN;
    g->br = pres && br ? m->br : NAN;
    g->dist = pres ? mr60_distance(m, now) : NAN;
    g->n = pres ? (np ? np : 1) : 0;
    g->ntg = np > GROVE_RADAR_TG ? GROVE_RADAR_TG : np;
    for (int i = 0; i < g->ntg; i++) {
        g->tg[i][0] = pp[i][0];
        g->tg[i][1] = pp[i][1];
        g->tg[i][2] = pp[i][2];
    }
    g->lux = lux;
    g->fov = MR60_FOV_DEG;
    g->rng = MR60_RANGE_M;
    g->vr = MR60_VITALS_M;
}

size_t mr60_frame(uint8_t *out, size_t cap, uint16_t id, uint16_t type, const uint8_t *data, uint16_t len)
{
    if (!out || cap < 9u + len) return 0;
    out[0] = 0x01;
    out[1] = (uint8_t)(id >> 8);
    out[2] = (uint8_t)id;
    out[3] = (uint8_t)(len >> 8);
    out[4] = (uint8_t)len;
    out[5] = (uint8_t)(type >> 8);
    out[6] = (uint8_t)type;
    out[7] = cksum(out, 7);
    if (len) memcpy(out + 8, data, len);
    out[8 + len] = cksum(out + 8, len);
    return 9u + len;
}
