/**
 * piezo_voice_core.c - a voice out of the Recon's own beeper: the arithmetic (piezo_voice_core.h).
 */
#ifdef __XTENSA__
#pragma GCC optimize ("O2")          /* a block every 4 ms: for speed, where the rest of the firmware is for size */
#endif

#include "piezo_voice_core.h"

#include <math.h>
#include <string.h>

#define RATE    16000.0f
#define PI2     6.2831853f
#define SWING   0.95f                /* of the way to either end: the rounding needs the rest */
#define NORMAL  0.09f                /* a levelled talker's speech, RMS (TALK's, measured: -20.9 dBFS, within 0.3) */

static float db(float d) { return powf(10.0f, d / 20.0f); }
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline int dist(uint16_t a, uint16_t b) { return (int16_t)(uint16_t)(a - b); }

/* ------------------------------------------------------------ the voice up */
#define LIFT_SEAM  64                /* samples before the place it reads that are compared too */
#define LIFT_LEAST 80                /* samples it goes back, at the least */
#define LIFT_MOST  288               /* ... and at the most: 18 ms, a period of the lowest voice and some more */
#define LIFT_START (PVC_LIFT_PAST - PVC_LIFT_TAPS / 2 - 1)     /* a block behind, and half the filter: 4.6 ms */
#define LIFT_STEP  0.05f             /* the rate, from one block to the next */
#define LIFT_SURE  3                 /* pitches that say which voice it is */

/* The sum of a times b, n samples (one at the least), every step-th. What is looked for here is looked for with this:
 * written so that it is the chip's own loop, two loads and a multiply-add. */
static inline float across(const float *a, const float *b, int n, int step)
{
    float s = 0;
    do s += *a * *b, a += step, b += step;
    while (--n);
    return s;
}

/* The place q of what is kept, between its samples too. */
static inline float lift_read(const pvc_lift_t *u, float q)
{
    const int i = (int)q;
    return across(u->fir[(int)((q - (float)i) * PVC_LIFT_PART + 0.5f)], u->x + i - (PVC_LIFT_TAPS / 2 - 1), PVC_LIFT_TAPS, 1);
}

/* How far back the voice was most like what it is from a on, n samples (an even number): every other place by every other
 * sample, then the two next to the best. A place much quieter than this one is not like it. */
static int lift_back(const float *a, int n)
{
    const float least = 0.01f * across(a, a, n / 2, 2) + 1e-9f;
    float bb = across(a - LIFT_LEAST, a - LIFT_LEAST, n / 2, 2), most = 0, of = 0;
    int best = 0;
    for (int l = LIFT_LEAST; l <= LIFT_MOST; l += 2) {
        if (best) bb += a[-l] * a[-l] - a[n - l] * a[n - l];
        const float ab = across(a, a - l, n / 2, 2), s = ab * fabsf(ab), e = (bb > 0 ? bb : 0) + least;
        if (!best || s * of > most * e) most = s, of = e, best = l;
    }
    int back = best;
    most = of = 0;
    for (int l = best - 1; l <= best + 1; ++l) {
        const float ab = across(a, a - l, n, 1), s = ab * fabsf(ab), e = across(a - l, a - l, n, 1) + 2 * least;
        if (of == 0 || s * of > most * e) most = s, of = e, back = l;
    }
    return back;
}

static void lift_begin(pvc_lift_t *u)
{
    memset(u, 0, sizeof *u);
    u->rate = 1;
    u->at = LIFT_START;
    /* a low-pass at 7.2 kHz (Blackman), at each of the places between two samples */
    for (int p = 0; p <= PVC_LIFT_PART; ++p) {
        float sum = 0;
        for (int t = 0; t < PVC_LIFT_TAPS; ++t) {
            const float d = (float)(t - (PVC_LIFT_TAPS / 2 - 1)) - (float)p / PVC_LIFT_PART, r = (d + PVC_LIFT_TAPS / 2) / PVC_LIFT_TAPS;
            const float w = PI2 * 7200 / RATE;
            const float h = (fabsf(d) < 1e-4f ? w : sinf(w * d) / d) * (0.42f - 0.5f * cosf(PI2 * r) + 0.08f * cosf(2 * PI2 * r));
            u->fir[p][t] = h;
            sum += h;
        }
        for (int t = 0; t < PVC_LIFT_TAPS; ++t) u->fir[p][t] /= sum;
    }
}

/* The pitch of the last 32 ms that came, if it is a vowel: one more of those heard. */
static void lift_listen(pvc_lift_t *u)
{
    enum { N = 128, LO = 12, HI = 59 };              /* at 4 kHz: 333 to 68 Hz */
    const float *a = u->lo + PVC_LIFT_LO - N, e = across(a, a, N, 1);
    float c[HI + 2], bb = across(a - LO, a - LO, N, 1);
    int at = LO;
    if (e < 4e-4f * (float)N) return;                       /* (under 0.02 RMS: not the talker) */
    for (int l = LO; l <= HI; ++l) {                 /* how like it is what it was l samples ago */
        if (l > LO) bb += a[-l] * a[-l] - a[N - l] * a[N - l];
        c[l] = across(a, a - l, N, 1) / sqrtf(e * ((bb > 0 ? bb : 0) + 1e-3f * e));
        if (c[l] > c[at]) at = l;
    }
    const float best = c[at];
    if (best < 0.65f) return;
    for (int d = 3; d >= 2; --d) {                   /* (two or three periods are as like each other as one) */
        int l = (at + d / 2) / d;
        if (l <= LO + 1) continue;
        l += c[l + 1] > c[l] ? 1 : c[l - 1] > c[l] ? -1 : 0;
        if (c[l] < 0.9f * best) continue;
        at = l;
        break;
    }
    if (at == LO || at == HI) return;
    const float k = c[at - 1] - 2 * c[at] + c[at + 1], off = k < -1e-6f ? clampf(0.5f * (c[at - 1] - c[at + 1]) / k, -0.5f, 0.5f) : 0;
    u->heard[u->n++ % PVC_LIFT_HEARD] = RATE / 4 / ((float)at + off);

    float s[PVC_LIFT_HEARD];
    const int n = u->n < PVC_LIFT_HEARD ? (int)u->n : PVC_LIFT_HEARD;
    for (int i = 0; i < n; ++i) {
        int j = i;
        for (; j > 0 && s[j - 1] > u->heard[i]; --j) s[j] = s[j - 1];
        s[j] = u->heard[i];
    }
    u->pitch = s[n / 2];
    u->deep = s[n / 3 > LIFT_SURE - 1 ? n / 3 : n > LIFT_SURE - 1 ? LIFT_SURE - 1 : n - 1];
}

/* After this block the next one would want what has not come yet. */
static inline bool lift_far(const pvc_lift_t *u)
{
    return u->rate > 1 && u->at + (2 * u->rate - 1) * PVC_IN + PVC_LIFT_TAPS / 2 + 1 > PVC_LIFT_PAST + PVC_IN;
}

/* A block of the voice, moved up: in to out (PVC_IN samples each; not the same). */
static void lift_run(pvc_lift_t *u, float most, const float *in, float *out)
{
    float y[PVC_IN + 4];                             /* what comes, and the four before it */
    memcpy(y, u->wait + (u->turn + PVC_LIFT_AHEAD - 4) % PVC_LIFT_AHEAD, 4 * sizeof(float));
    memcpy(y + 4, in, PVC_IN * sizeof(float));
    memmove(u->x, u->x + PVC_IN, PVC_LIFT_PAST * sizeof(float));
    memcpy(u->x + PVC_LIFT_PAST, u->wait + u->turn, PVC_IN * sizeof(float));
    memcpy(u->wait + u->turn, in, PVC_IN * sizeof(float));
    u->turn = (u->turn + PVC_IN) % PVC_LIFT_AHEAD;
    u->at -= PVC_IN;
    memmove(u->lo, u->lo + PVC_IN / 4, (PVC_LIFT_LO - PVC_IN / 4) * sizeof(float));
    for (int i = 0; i < PVC_IN / 4; ++i) {
        float a = 0;
        for (int t = 0; t < 8; ++t) a += y[4 * i + t];
        u->lo[PVC_LIFT_LO - PVC_IN / 4 + i] = a / 8;
    }
    const float to = u->low ? 1 + most : 1;
    u->rate += clampf(to - u->rate, -LIFT_STEP, LIFT_STEP);
    const bool far = lift_far(u);
    if (++u->blocks >= (u->n < LIFT_SURE ? 4 : 8) && !far) {                 /* (not in a block that has the other search to do) */
        u->blocks = 0;
        lift_listen(u);
        if (u->low) u->low = u->n < 8 || u->pitch < PVC_LIFT_HIGH || u->deep < PVC_LIFT_LOW;
        else u->low = u->n >= LIFT_SURE && u->deep < PVC_LIFT_LOW;
    }
    const float r = u->rate;
    if (r == 1) {                                    /* as it is: sample for sample */
        const int q = (int)(u->at + 0.5f);
        const float off = u->at - (float)q;
        memcpy(out, u->x + q, PVC_IN * sizeof(float));
        for (int i = 0; off != 0 && i < PVC_IN; ++i) out[i] += (PVC_IN - i) * (1.0f / PVC_IN) * (lift_read(u, (float)(q + i) + off) - out[i]);
        u->at = (float)(q + PVC_IN);
        return;
    }
    int back = 0;
    if (far) {                                       /* in this block it goes over to where the sound was the same some periods ago */
        back = lift_back(u->x + (int)u->at - LIFT_SEAM, (LIFT_SEAM + (int)(PVC_IN * r)) & ~1);
        ++u->backs;
    }
    for (int i = 0; i < PVC_IN; ++i) {
        const float q = u->at + (float)i * r, v = lift_read(u, q);
        out[i] = back ? v + ((float)i + 0.5f) * (1.0f / PVC_IN) * (lift_read(u, q - (float)back) - v) : v;
    }
    u->at += PVC_IN * r - (float)back;
}

/* ------------------------------------------------------------ the path */
static void path_filter(pvc_path_t *p, float warm)
{
    /* 16 to 48 kHz: a low-pass at 8.6 kHz, 48 taps (Blackman), 16 of them for each of the three */
    /* Fold a low shelf into the same taps. No extra block delay or work per sample. */
    const float low = db(warm);
    const int n = 3 * PVC_TAPS;
    float sum = 0;
    for (int i = 0; i < n; ++i) {
        const float t = i - (n - 1) / 2.0f, r = (i + 0.5f) / n;
        const float pass = sinf(PI2 * 8600 / PVC_HZ * t) + (low - 1) * sinf(PI2 * 3300 / PVC_HZ * t);
        const float h = pass / t * (0.42f - 0.5f * cosf(PI2 * r) + 0.08f * cosf(2 * PI2 * r));
        p->fir[i % 3][i / 3] = h;
        sum += h;
    }
    for (int i = 0; i < n; ++i) p->fir[i % 3][i / 3] *= 3 * low / sum;
}

void pvc_path_set(pvc_path_t *p, const pvc_set_t *set)
{
    if (set->up > 0 && !(p->set.up > 0)) lift_begin(&p->lift);
    if (set->net > 0 && !(p->set.net > 0)) vnet_over(&p->net, true);
    if (set->warm != p->set.warm) path_filter(p, set->warm);
    p->set = *set;
    p->drive = db(set->drive);
}

void pvc_path_over(pvc_path_t *p, int voice)
{
    pvc_lift_t *u = &p->lift;
    p->lev = NORMAL;
    vnet_over(&p->net, true);
    vcut_over(&p->cut);
    memset(p->hist, 0, sizeof p->hist);
    memset(u->wait, 0, sizeof u->wait);
    memset(u->x, 0, sizeof u->x);
    memset(u->lo, 0, sizeof u->lo);
    u->at = LIFT_START;
    u->n = 0;
    if (voice) u->low = voice == PVC_VOICE_LOW;
    u->rate = u->low && p->set.up > 0 ? 1 + p->set.up / 100 : 1;
}

void pvc_path_back(pvc_path_t *p, const float *past, int n)
{
    pvc_lift_t *u = &p->lift;
    for (int i = 0; i < PVC_LIFT_AHEAD; ++i) {
        const int k = n - PVC_LIFT_AHEAD + i;
        u->wait[(u->turn + i) % PVC_LIFT_AHEAD] = k >= 0 ? past[k] : 0;
    }
    n -= PVC_LIFT_AHEAD;
    const int k = n < 0 ? 0 : n < PVC_LIFT_PAST ? n : PVC_LIFT_PAST;
    memset(u->x, 0, sizeof u->x);
    if (k) memcpy(u->x + PVC_LIFT_PAST + PVC_IN - k, past + n - k, (size_t)k * sizeof(float));
    vnet_over(&p->net, false);
    vcut_over(&p->cut);
    memset(p->hist, 0, sizeof p->hist);
}

void pvc_path_init(pvc_path_t *p, const pvc_set_t *set)
{
    memset(p, 0, sizeof *p);
    vnet_init(&p->net);
    vcut_init(&p->cut);
    p->set.warm = -1;                /* build the filter even at zero */
    pvc_path_set(p, set);
    pvc_path_over(p, PVC_VOICE_HIGH);
    p->gain = 1;
}

void pvc_path_wave(pvc_path_t *p, const float *in, float *wave)
{
    float x[PVC_IN], e = 0;
    if (p->set.up > 0) lift_run(&p->lift, p->set.up / 100, in, x);
    else memcpy(x, in, sizeof x);
    for (int i = 0; i < PVC_IN; ++i) e += x[i] * x[i];
    e = sqrtf(e / PVC_IN);
    /* the talker's level, from what is speech, over some seconds of it: 3 dB off are left as they are */
    if (e > 0.1f * p->lev && e > 0.004f) p->lev = sqrtf(p->lev * p->lev + 0.002f * (e * e - p->lev * p->lev));
    const float off = NORMAL / p->lev;
    float g = p->gain;
    p->gain = clampf(off > 1.41f ? off / 1.41f : off < 0.71f ? off / 0.71f : 1, 0.5f, 4);
    const float dg = (p->gain - g) / PVC_IN;
    for (int i = 0; i < PVC_IN; ++i) x[i] *= g += dg;
    if (p->set.net > 0) vnet_run(&p->net, x, x);

    memmove(p->hist, p->hist + PVC_IN, PVC_TAPS * sizeof(float));
    for (int i = 0; i < PVC_IN; ++i) p->hist[PVC_TAPS + i] = x[i] * p->drive;
    float *w = wave;
    for (int i = 0; i < PVC_IN; ++i) {
        const float *h = p->hist + PVC_TAPS + i;
        for (int k = 0; k < 3; ++k) {
            const float *f = p->fir[k];
            float a = 0;
            for (int t = 0; t < PVC_TAPS; ++t) a += f[t] * h[-t];
            *w++ = a;
        }
    }
    vcut_run(&p->cut, wave, PVC_OUT);
}

/* n of 32 bits on, in the middle. */
static inline uint32_t pulse(int n) { return n >= 32 ? ~0u : ((1u << n) - 1) << ((32 - n) >> 1); }

bool pvc_path_bits(pvc_path_t *p, const float *wave, uint32_t *bits, int how)
{
    const float m0 = p->mid, step = PVC_BLOCK_US / 20000.0f, f0 = p->fade;
    p->mid = how == PVC_OFF ? (m0 > step + 0.001f ? m0 - step : 0) : (m0 < 1 - step - 0.001f ? m0 + step : 1);
    p->fade = how == PVC_ON ? 1 : 0;
    if (m0 <= 0 && p->mid <= 0) {
        memset(bits, 0, PVC_WORDS * sizeof *bits);
        p->e1 = p->e2 = 0;
        return true;
    }
    const float dm = (p->mid - m0) / PVC_OUT, df = (p->fade - f0) / PVC_OUT;
    float m = m0, f = f0;
    int32_t e1 = p->e1, e2 = p->e2;
    for (int i = 0; i < PVC_OUT; ++i) {
        m += dm;
        f += df;
        const float at = 16 * 65536 * m * m * (3 - 2 * m);           /* the middle, come to and left with no corner */
        const int32_t u = (int32_t)(at * (1 + SWING * f * wave[i]));
        for (int k = 0; k < 2; ++k) {
            const int32_t w = u + 2 * e1 - e2;
            int n = (w + 32768) >> 16;
            n = n < 0 ? 0 : n > 32 ? 32 : n;
            e2 = e1;
            e1 = w - n * 65536;
            e1 = e1 < -65536 ? -65536 : e1 > 65536 ? 65536 : e1;
            *bits++ = pulse(n);
        }
    }
    p->e1 = e1;
    p->e2 = e2;
    return false;
}

/* ------------------------------------------------------------ a hole bridged */
#define LAG_LO  20                   /* 400 Hz */
#define LAG_HI  133                  /* 60 */
#define WIN     184                  /* samples compared: 23 ms */
#define TURN    64                   /* points of a pitch period, to lay two of them over each other */

/* A vowel's period, in samples: how far from the WIN samples at x (dir -1: before them, 1: after) the sound is like
 * them most; how like, 0 .. 1, to r. q: room for LAG_HI + 1. */
static int period(const float *x, int dir, float *r, float *q)
{
    float own = 1e-9f;
    for (int i = 0; i < WIN; ++i) own += x[i] * x[i];
    int at = LAG_LO;
    for (int l = LAG_LO; l <= LAG_HI; ++l) {
        const float *y = x + dir * l;
        float c = 0, e = 1e-9f;
        for (int i = 0; i < WIN; ++i) {
            c += x[i] * y[i];
            e += y[i] * y[i];
        }
        q[l] = c / sqrtf(own * e);
        if (q[l] > q[at]) at = l;
    }
    /* two or three periods are as like each other as one: the shortest that is nearly as good */
    for (int d = 4; d >= 2; --d) {
        const int mid = (at + d / 2) / d;
        for (int l = mid - 2; l <= mid + 2; ++l)
            if (l >= LAG_LO && q[l] > 0.88f * q[at] && q[l] >= q[l - (l > LAG_LO)] && q[l] >= q[l + 1]) {
                *r = q[l];
                return l;
            }
    }
    *r = q[at] > 0 ? q[at] : 0;
    return at;
}

/* A period p long at x as a loop: its last quarter bent (by `off` at its end) so that it runs into its start. One
 * sample more than p, the first again, for what lies in between. */
static void loop_of(const float *x, int p, float off, float *to)
{
    const int m = p / 4;
    memcpy(to, x, (size_t)p * sizeof(float));
    for (int j = 1; j <= m; ++j) to[p - m + j - 1] += off * j / m;
    to[p] = to[0];
}

/* The loop at turn t (whole turns left out). */
static inline float loop_at(const float *c, int p, float t)
{
    t = (t - floorf(t)) * p;
    const int i = (int)t < p ? (int)t : p - 1;
    return c[i] + (t - i) * (c[i + 1] - c[i]);
}

/* i of an endless way forth and back over n samples. */
static inline int fold(int i, int n)
{
    i %= 2 * n;
    return i < n ? i : 2 * n - 1 - i;
}

int pvc_bridge(const float *past, const float *next, float *out, int n, bool dip, float *work)
{
    const float *end = past + PVC_PAST;              /* (where the hole begins) */
    float *ca = work, *cb = work + LAG_HI + 2, *q = work + 2 * (LAG_HI + 2);           /* (ca, cb: a period and one; q: the search) */
    float ra, rb = 0;
    const int pa = period(end - WIN, -1, &ra, q), pb = next ? period(next, 1, &rb, q) : 0;
    const bool va = ra > 0.55f, vb = rb > 0.55f;
    loop_of(end - pa, pa, end[-pa - 1] - end[-1], ca);
    if (next) loop_of(next, pb, next[0] - next[pb], cb);
    const float fa = 1.0f / pa, fb = next ? 1.0f / pb : fa, jump = end[-1] - end[-pa - 1];

    if (va && vb && !dip && pa < 2 * pb && pb < 2 * pa) {
        /* a vowel goes on over the hole: the two periods laid over each other (b's is s turns ahead of a's), the one
         * led into the other, the pitch with it, and as many whole turns in all as come out on the next one's start */
        float best = -1e9f;
        int s = 0;
        for (int t = 0; t < TURN; ++t) {
            float c = 0;
            for (int k = 0; k < TURN; k += 2) c += loop_at(ca, pa, (float)k / TURN) * loop_at(cb, pb, (float)(k + t) / TURN);
            if (c > best) best = c, s = t;
        }
        const float shift = (float)s / TURN, all = n * (fa + fb) / 2;
        const float over = floorf(all + shift + 0.5f) - shift - all;                 /* (at most half a turn) */
        for (int i = 0; i < n; ++i) {
            const float x = (float)i / n, w = x * x * (3 - 2 * x);
            const float t = i * (fa + (fb - fa) * x / 2) + over * w;
            out[i] = (1 - w) * loop_at(ca, pa, t) + w * loop_at(cb, pb, t + shift);
            if (i < 16) out[i] += jump * (1 - i / 16.0f);
        }
        return 2;
    }
    /* each side goes on by itself and fades into the other: a vowel turns on, anything else runs back the way it
     * came (noise stays noise, and no period of it can be heard) */
    for (int i = 0; i < n; ++i) {
        const int j = n - 1 - i;
        const float x = (float)i / n;
        float a = va ? loop_at(ca, pa, i * fa) + (i < 16 ? jump * (1 - i / 16.0f) : 0) : end[-1 - fold(i, PVC_PAST)];
        float b = !next ? 0 : vb ? loop_at(cb, pb, -(j + 1) * fb) : next[fold(j, TALK_FRAME_N)];
        float wa, wb;
        if (!next) wa = 1 - 0.5f * x, wb = 0;        /* (half of it left: what comes may come now) */
        else if (dip) wa = clampf(1 - 2.2f * x, 0, 1), wb = clampf(2.2f * x - 1.2f, 0, 1);
        else wa = cosf(PI2 / 4 * x), wb = sinf(PI2 / 4 * x);
        out[i] = wa * a + wb * b;
    }
    return va || vb ? 1 : 0;
}

/* ------------------------------------------------------------ the frames */
#define START    4                   /* an over begins with so many frames here, */
#define START_MS 130                 /* ... or so long after its first; */
#define AGAIN    3                   /* ... and when it had run out, with so many */
#define AGAIN_MS 100
#define SHED     5                   /* so many here: a pause is cut short by one, */
#define SHED_ANY 8                   /* ... so many: the shortest too, */
#define SHED_ALL 26                  /* ... so many, a second behind: whatever it is */

bool pvc_frame(pvc_frame_t *to, const talk_frame_t *f, uint8_t over)
{
    if ((f->codec != TALK_CODEC_ADPCM && f->codec != TALK_CODEC_OPUS) || f->ndata < 0 || f->ndata > PVC_BYTES) return false;
    to->over = over;
    to->codec = f->codec;
    to->flags = f->flags;
    to->seq = f->seq;
    to->st = f->st;
    to->n = (uint8_t)f->ndata;
    to->voice = 0;
    if (f->ndata) memcpy(to->data, f->data, (size_t)f->ndata);
    return true;
}

void pvc_init(pvc_t *v, const pvc_set_t *set, pvc_opus_t opus, void *dec)
{
    memset(v, 0, sizeof *v);
    pvc_path_init(&v->path, set);
    v->opus = opus;
    v->dec = dec;
    v->after = PVC_AFTER;
    v->at = v->end = PVC_BACK;
    /* 8 to 16 kHz: the samples in between (a half-band of 63 taps, its other half the samples themselves) */
    float sum = 0;
    for (int i = 0; i < PVC_UP; ++i) {
        const float t = i + 0.5f, r = t / PVC_UP;
        v->half[i] = sinf(PI2 / 2 * t) / t * (0.42f + 0.5f * cosf(PI2 / 2 * r) + 0.08f * cosf(PI2 * r));
        sum += 2 * v->half[i];
    }
    for (int i = 0; i < PVC_UP; ++i) v->half[i] /= sum;
}

static pvc_frame_t *here(pvc_t *v, uint16_t seq)
{
    const int i = seq % PVC_SLOTS;
    return v->here[i] && v->slot[i].seq == seq ? &v->slot[i] : 0;
}

bool pvc_put(pvc_t *v, const pvc_frame_t *f, uint32_t now)
{
    if (v->open && f->over != v->over) {
        pvc_stop(v);
        return false;
    }
    if (!v->open) {
        if (!f->n) return true;                      /* (an END by itself: nothing to say) */
        if (!pvc_idle(v)) return false;              /* (the last of the over before it) */
        memset(v->here, 0, sizeof v->here);
        v->over = f->over;
        v->open = true;
        v->playing = v->dry = v->ended = v->held = v->quiet = false;
        v->play = f->seq;
        v->newest = (uint16_t)(f->seq - 1);
        v->level = NORMAL;
        v->wide = f->codec == TALK_CODEC_OPUS;
        pvc_path_over(&v->path, f->voice);
        memset(v->pcm, 0, (size_t)v->at * sizeof(float));                    /* (a notice early in it: nothing of the last one) */
        memset(v->past, 0, sizeof v->past);
        memset(v->old, 0, sizeof v->old);
        if (v->wide && v->opus) v->opus(v->dec, 0, 0, 0, false);
    }
    if (f->n && (f->codec == TALK_CODEC_OPUS) != v->wide) {             /* (an END by itself may be in either) */
        ++v->n.bad;
        return true;
    }
    const int d = dist(f->seq, v->play);
    if (here(v, f->seq)) {
        ++v->n.copies;
        return true;
    }
    if (d < 0) {
        if (v->playing || v->dry || d <= -PVC_SLOTS / 2) {
            ++v->n.late;
            return true;
        }
        v->play = f->seq;                            /* (the first two came the wrong way round) */
    }
    if (dist(v->newest, v->play) < 0) v->first = now;
    while (dist(f->seq, v->play) >= PVC_SLOTS) {     /* far ahead: what is too old for it goes */
        if (here(v, v->play)) ++v->n.cut;
        v->here[v->play++ % PVC_SLOTS] = false;
        v->held = false;
    }
    if (dist(v->newest, v->play) < -1) v->newest = (uint16_t)(v->play - 1);
    v->slot[f->seq % PVC_SLOTS] = *f;
    v->here[f->seq % PVC_SLOTS] = true;
    if (dist(f->seq, v->newest) > 0) v->newest = f->seq;
    if (f->flags & TALK_F_END) {
        v->ended = true;
        v->last = f->seq;
    }
    return true;
}

void pvc_stop(pvc_t *v)
{
    if (!v->open || v->ended) return;
    v->ended = true;
    v->last = v->newest;
}

void pvc_cut(pvc_t *v)
{
    v->open = false;
    v->at = v->end;
}

int pvc_behind(const pvc_t *v)
{
    if (!v->open) return 0;
    const int n = dist(v->newest, v->play) + 1;
    return (n > 0 ? n : 0) * TALK_FRAME_MS + (v->end - v->at) * 1000 / (int)RATE;
}

/* Room for n samples more (16 kHz), after what is there; of what was said, the last PVC_BACK stay. */
static float *room(pvc_t *v, int n)
{
    const int gone = v->at - PVC_BACK;
    if (gone > 0) {
        memmove(v->pcm, v->pcm + gone, (size_t)(v->end - gone) * sizeof(float));
        v->at -= gone;
        v->end -= gone;
    }
    float *to = v->pcm + v->end;
    v->end += n;
    return to;
}

/* n samples of 8 kHz to be said next. */
static void say8(pvc_t *v, const float *x, int n)
{
    if (n < PVC_PAST) memmove(v->past, v->past + n, (size_t)(PVC_PAST - n) * sizeof(float));
    const int k = n < PVC_PAST ? n : PVC_PAST;
    memcpy(v->past + PVC_PAST - k, x + n - k, (size_t)k * sizeof(float));
    float *to = room(v, 2 * n), *old = v->old;
    const int len = 2 * PVC_UP;
    for (int i = 0; i < n; ++i) {                    /* (16 samples late: 2 ms) */
        memmove(old, old + 1, (size_t)(len - 1) * sizeof(float));
        old[len - 1] = x[i];
        float a = 0;
        for (int t = 0; t < PVC_UP; ++t) a += v->half[t] * (old[PVC_UP - 1 - t] + old[PVC_UP + t]);
        *to++ = old[PVC_UP - 1];
        *to++ = a;
    }
}

/* A frame's 8 kHz samples, running on from what went before. Its length. */
static int read8(const pvc_t *v, const pvc_frame_t *f, float *x, int16_t *s16)
{
    talk_adpcm_t st = f->st;
    const int n = 2 * f->n;
    talk_adpcm_decode(&st, f->data, n, s16);
    const float off = v->past[PVC_PAST - 1] - f->st.pred / 32768.0f;         /* (0 after the frame before it) */
    for (int i = 0; i < n; ++i) x[i] = s16[i] / 32768.0f + (i < 32 ? off * (1 - i / 32.0f) : 0);
    return n;
}

/* Whether the frame just read (s16) is a pause, and can be left out for it. */
static bool leave_out(pvc_t *v, int n16)
{
    float e = 0;
    for (int i = 0; i < n16; ++i) e += (float)v->s16[i] * v->s16[i];
    const float r = sqrtf(e / n16) / 32768;
    const bool was = v->quiet;
    v->level = r > v->level * 0.97f ? r : v->level * 0.97f;
    v->quiet = r < 0.125f * v->level;
    const int n = dist(v->newest, v->play) + 1;
    if (v->ended) return false;                      /* (nothing more comes: it may take its time) */
    if (n >= SHED_ALL && !v->quiet) {
        ++v->n.cut;
        return true;
    }
    if (!v->quiet || n < SHED || (!was && n < SHED_ANY)) return false;
    ++v->n.skipped;
    return true;
}

/* ... of 16 kHz. */
static void say16(pvc_t *v, int n)
{
    float *to = room(v, n);
    for (int i = 0; i < n; ++i) to[i] = v->s16[i] / 32768.0f;
}

/* It is over: what the path still holds is to be said too. */
static void close_it(pvc_t *v)
{
    v->open = false;
    memset(room(v, PVC_TAIL), 0, PVC_TAIL * sizeof(float));
}

/* What comes next, put behind what is there. False: nothing, for now or for good (then not open). */
static bool load(pvc_t *v, uint32_t now)
{
    while (v->open) {
        if (v->ended && dist(v->play, v->last) > 0) {
            close_it(v);
            return false;
        }
        const int ahead = dist(v->newest, v->play) + 1;                      /* from the next one to the newest */
        if (!v->playing) {
            if (ahead <= 0) return false;
            if (!v->ended && ahead < (v->dry ? AGAIN : START) && now - v->first < (v->dry ? AGAIN_MS : START_MS)) return false;
            while (!here(v, v->play)) ++v->play;                             /* (lost while there was silence) */
            v->playing = true;
            v->dry = v->held = false;
        }
        const bool opus = v->wide;
        pvc_frame_t *f = here(v, v->play);
        if (f) {
            int n = 0;
            if (!opus) n = read8(v, f, v->one, v->s16);
            else if (f->n && v->opus && (n = v->opus(v->dec, f->data, f->n, v->s16, false)) < 0) ++v->n.bad, n = 0;
            v->here[v->play % PVC_SLOTS] = false;
            const bool out = n && !v->held && leave_out(v, n);
            ++v->play;
            v->held = false;
            if (!n || out) continue;
            if (opus) say16(v, n);
            else say8(v, v->one, n);
            ++v->n.frames;
            return true;
        }
        int gap = 1;                                 /* this one is missing: so are .. */
        while (gap < ahead && !here(v, (uint16_t)(v->play + gap))) ++gap;
        f = here(v, (uint16_t)(v->play + gap));
        if (f && v->held) {                          /* .. and one of them has had its stand-in */
            ++v->play;
            v->held = false;
            continue;
        }
        if (f && !f->n) {                            /* (there is nothing more but the over's end) */
            v->play = f->seq;
            continue;
        }
        if (!f && (v->held || v->ended)) break;
        if (opus) {
            const bool fec = f && gap == 1;
            const int n = v->opus ? v->opus(v->dec, fec ? f->data : 0, fec ? f->n : 0, v->s16, fec) : 0;
            if (n <= 0) break;
            say16(v, n);
            if (f) v->play = (uint16_t)(v->play + (gap > 2 ? gap - 1 : 1));
        } else {
            int n = TALK_FRAME_N;
            if (f) {
                talk_adpcm_t st = f->st;
                memset(v->s16, 0, sizeof v->s16);
                talk_adpcm_decode(&st, f->data, 2 * f->n, v->s16);
                for (int i = 0; i < n; ++i) v->next[i] = v->s16[i] / 32768.0f;
                if (gap > 1) n *= 2;
                v->play = (uint16_t)(v->play + gap);
            }
            pvc_bridge(v->past, f ? v->next : 0, v->one, n, gap > 2, v->work);
            say8(v, v->one, n);
        }
        if (f) ++v->n.bridged;
        else ++v->n.held, v->held = true;
        return true;
    }
    if (v->open) {                                   /* it has run out: until it has filled again, silence; or for good */
        if (v->ended) close_it(v);
        v->playing = v->held = false;
        v->dry = true;
        memset(v->past, 0, sizeof v->past);
        memset(v->old, 0, sizeof v->old);
    }
    return false;
}

/* ------------------------------------------------------------ the turn */
static bool low_all(const pvc_t *v) { return !(v->high & ((1u << PVC_WAY) - 1)); }

bool pvc_over(const pvc_t *v) { return !v->open && v->at >= v->end && low_all(v); }

void pvc_run(pvc_t *v, int who, uint32_t now, bool *pin, uint32_t *bits)
{
    if (who == PVC_NOTICE) {
        if (!v->own) ++v->n.notices;
        v->own = true;
        v->own_ms = now;
    } else if (v->own && now - v->own_ms >= v->after) {
        v->own = false;
    }
    if (who == PVC_MUTED) pvc_cut(v);
    if (who != PVC_FREE) {                           /* the beeper is not ours */
        if (*pin && who == PVC_NOTICE) {             /* .. any more: what was on its way to it is to be said again */
            int k = 1;
            for (int i = 0; i < PVC_WAY; ++i) k += v->said >> i & 1;
            if (k > 1) v->at -= k * PVC_IN + pvc_path_held(&v->path);
            if (v->at < 0) v->at = 0;
            if (k > 1) pvc_path_back(&v->path, v->pcm, v->at);
        }
        *pin = false;
        v->path.mid = v->path.fade = 0;
    }
    const bool say = v->open || v->at < v->end;
    if (!*pin && who == PVC_FREE && !v->own && say && low_all(v)) *pin = true;
    if (*pin && !say && low_all(v)) *pin = false;

    int how = PVC_OFF;
    bool voice = false;
    if (*pin && say) {
        how = PVC_REST;
        if (v->path.mid >= 1) {
            if (v->end - v->at <= PVC_IN) load(v, now);                      /* (a block ahead: whether this one is the last) */
            const int left = v->end - v->at;
            if (left > 0) {
                float *x = v->pcm + v->at;
                if (left < PVC_IN) {                 /* (an over's last frame is as long as it is) */
                    memset(v->work, 0, PVC_IN * sizeof(float));
                    memcpy(v->work, x, (size_t)left * sizeof(float));
                    x = v->work;
                }
                pvc_path_wave(&v->path, x, v->wave);
                voice = true;
                v->at += left < PVC_IN ? left : PVC_IN;
                if (left > PVC_IN) how = PVC_ON;     /* (else out with it) */
            } else if (v->dry) {
                ++v->n.dry;
            }
        }
    } else if (say && (v->playing || v->at < v->end)) {
        ++v->n.wait;
    }
    if (!voice) memset(v->wave, 0, sizeof v->wave);
    const bool low = pvc_path_bits(&v->path, v->wave, bits, how);
    v->high = (uint16_t)(v->high << 1 | !low);
    v->said = (uint16_t)(v->said << 1 | voice);
}
