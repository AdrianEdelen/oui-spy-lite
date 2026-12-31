/**
 * talk_core.c - TALK's arithmetic (talk_core.h). Plain C, tested on the host (test/host/talk_test.cpp).
 */
#include "talk_core.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------ IMA ADPCM */
static const int16_t k_step[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
static const int8_t k_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

void talk_adpcm_init(talk_adpcm_t *s)
{
    s->pred = 0;
    s->index = 0;
}

/* The decoder's step for code, the state moved on (the encoder runs the same so the two agree). */
static inline void adpcm_apply(talk_adpcm_t *s, int code)
{
    int step = k_step[s->index];
    int vp = step >> 3;
    if (code & 4) vp += step;
    if (code & 2) vp += step >> 1;
    if (code & 1) vp += step >> 2;
    int p = s->pred + ((code & 8) ? -vp : vp);
    s->pred = (int16_t)(p > 32767 ? 32767 : p < -32768 ? -32768 : p);
    int i = s->index + k_index[code & 15];
    s->index = (uint8_t)(i < 0 ? 0 : i > 88 ? 88 : i);
}

static inline int adpcm_code(talk_adpcm_t *s, int x)
{
    int step = k_step[s->index];
    int diff = x - s->pred, code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    if (diff >= step) {
        code |= 4;
        diff -= step;
    }
    step >>= 1;
    if (diff >= step) {
        code |= 2;
        diff -= step;
    }
    step >>= 1;
    if (diff >= step) code |= 1;
    adpcm_apply(s, code);
    return code;
}

void talk_adpcm_encode(talk_adpcm_t *s, const int16_t *pcm, int n, uint8_t *out)
{
    for (int i = 0; i + 1 < n; i += 2) {
        int lo = adpcm_code(s, pcm[i]);
        int hi = adpcm_code(s, pcm[i + 1]);
        out[i / 2] = (uint8_t)(lo | hi << 4);
    }
}

void talk_adpcm_decode(talk_adpcm_t *s, const uint8_t *in, int n, int16_t *pcm)
{
    for (int i = 0; i + 1 < n; i += 2) {
        uint8_t b = in[i / 2];
        adpcm_apply(s, b & 15);
        pcm[i] = s->pred;
        adpcm_apply(s, b >> 4);
        pcm[i + 1] = s->pred;
    }
}

/* ------------------------------------------------------------ the frame */
int talk_frame_build(const talk_frame_t *f, uint8_t *out, int cap)
{
    int need;
    if (f->codec == TALK_CODEC_ADPCM) {
        if (f->ndata < 0 || f->ndata > TALK_FRAME_N / 2 || f->st.index > 88) return 0;
        need = TALK_HDR_LEN + TALK_ADPCM_HDR + f->ndata;
    } else if (f->codec == TALK_CODEC_OPUS || f->codec == TALK_CODEC_TEST) {
        if (f->ndata < 0 || (f->codec == TALK_CODEC_OPUS && f->ndata > TALK_OPUS_MAX)) return 0;
        need = TALK_HDR_LEN + f->ndata;
    } else {
        return 0;
    }
    if (need > cap) return 0;
    out[0] = (uint8_t)(TALK_WIRE_VER << 4 | (f->codec & 15));
    out[1] = f->sess;
    out[2] = (uint8_t)(f->seq & 0xff);
    out[3] = (uint8_t)(f->seq >> 8);
    out[4] = f->flags;
    int o = TALK_HDR_LEN;
    if (f->codec == TALK_CODEC_ADPCM) {
        out[o++] = (uint8_t)((uint16_t)f->st.pred & 0xff);
        out[o++] = (uint8_t)((uint16_t)f->st.pred >> 8);
        out[o++] = f->st.index;
    }
    if (f->ndata) {
        if (f->data) memcpy(out + o, f->data, (size_t)f->ndata);
        else memset(out + o, 0, (size_t)f->ndata);
    }
    return need;
}

/* The header's first 5 bytes (both versions) and the codec's bytes (d, n of them) into f. */
static bool parse_frame(const uint8_t *in, const uint8_t *d, int n, talk_frame_t *f)
{
    memset(f, 0, sizeof *f);
    f->codec = in[0] & 15;
    f->sess = in[1];
    f->seq = (uint16_t)(in[2] | in[3] << 8);
    f->flags = in[4];
    if (f->codec == TALK_CODEC_ADPCM) {
        if (n < TALK_ADPCM_HDR) return false;
        f->st.pred = (int16_t)(d[0] | d[1] << 8);
        f->st.index = d[2];
        f->ndata = n - TALK_ADPCM_HDR;
        if (f->st.index > 88 || f->ndata > TALK_FRAME_N / 2) return false;
        f->data = d + TALK_ADPCM_HDR;
        return true;
    }
    f->ndata = n;                              /* another codec: its bytes as they are */
    f->data = d;
    return true;
}

bool talk_frame_parse(const uint8_t *in, int n, talk_frame_t *f)
{
    if (!in || n < TALK_HDR_LEN || (in[0] >> 4) != TALK_WIRE_VER) return false;
    return parse_frame(in, in + TALK_HDR_LEN, n - TALK_HDR_LEN, f);
}

int talk_frame_to_conv(const uint8_t *v1, int n, uint8_t ck, const uint8_t to[3], uint8_t *out, int cap)
{
    talk_frame_t f;
    if ((ck != TALK_CK_DM && ck != TALK_CK_GRP) || !to || !talk_frame_parse(v1, n, &f)) return 0;
    int need = n - TALK_HDR_LEN + TALK_V2_HDR;
    if (need > cap) return 0;
    out[0] = (uint8_t)(TALK_WIRE_VER2 << 4 | (v1[0] & 15));
    memcpy(out + 1, v1 + 1, TALK_HDR_LEN - 1);
    out[TALK_HDR_LEN] = ck;
    memcpy(out + TALK_HDR_LEN + 1, to, 3);
    memcpy(out + TALK_V2_HDR, v1 + TALK_HDR_LEN, (size_t)(n - TALK_HDR_LEN));
    return need;
}

bool talk_frame2_parse(const uint8_t *in, int n, talk_frame_t *f, uint8_t *ck, uint8_t to[3])
{
    if (!in || n < TALK_V2_HDR || (in[0] >> 4) != TALK_WIRE_VER2 || (in[5] != TALK_CK_DM && in[5] != TALK_CK_GRP)) return false;
    if (!parse_frame(in, in + TALK_V2_HDR, n - TALK_V2_HDR, f)) return false;
    *ck = in[5];
    memcpy(to, in + 6, 3);
    return true;
}

int talk_frame_samples(const talk_frame_t *f)
{
    return f->codec == TALK_CODEC_ADPCM ? 2 * f->ndata : 0;
}

/* ------------------------------------------------------------ filters */
static void bq_norm(talk_bq_t *f, double b0, double b1, double b2, double a0, double a1, double a2)
{
    f->b0 = (float)(b0 / a0);
    f->b1 = (float)(b1 / a0);
    f->b2 = (float)(b2 / a0);
    f->a1 = (float)(a1 / a0);
    f->a2 = (float)(a2 / a0);
    f->z1 = f->z2 = 0.0f;
}

void talk_bq_hpf(talk_bq_t *f, float fs, float fc, float q)
{
    double w = 2.0 * M_PI * fc / fs, c = cos(w), al = sin(w) / (2.0 * q);
    bq_norm(f, (1.0 + c) / 2.0, -(1.0 + c), (1.0 + c) / 2.0, 1.0 + al, -2.0 * c, 1.0 - al);
}

void talk_bq_lpf(talk_bq_t *f, float fs, float fc, float q)
{
    double w = 2.0 * M_PI * fc / fs, c = cos(w), al = sin(w) / (2.0 * q);
    bq_norm(f, (1.0 - c) / 2.0, 1.0 - c, (1.0 - c) / 2.0, 1.0 + al, -2.0 * c, 1.0 - al);
}

void talk_bq_peak(talk_bq_t *f, float fs, float fc, float q, float gain_db)
{
    double a = pow(10.0, gain_db / 40.0), w = 2.0 * M_PI * fc / fs, c = cos(w), al = sin(w) / (2.0 * q);
    bq_norm(f, 1.0 + al * a, -2.0 * c, 1.0 - al * a, 1.0 + al / a, -2.0 * c, 1.0 - al / a);
}

void talk_bq_hshelf(talk_bq_t *f, float fs, float fc, float s, float gain_db)
{
    double a = pow(10.0, gain_db / 40.0), w = 2.0 * M_PI * fc / fs, c = cos(w);
    double al = sin(w) / 2.0 * sqrt((a + 1.0 / a) * (1.0 / s - 1.0) + 2.0), sa = 2.0 * sqrt(a) * al;
    bq_norm(f, a * ((a + 1.0) + (a - 1.0) * c + sa), -2.0 * a * ((a - 1.0) + (a + 1.0) * c), a * ((a + 1.0) + (a - 1.0) * c - sa),
            (a + 1.0) - (a - 1.0) * c + sa, 2.0 * ((a - 1.0) - (a + 1.0) * c), (a + 1.0) - (a - 1.0) * c - sa);
}

float talk_bq_gain_db(const talk_bq_t *f, float fs, float hz)
{
    double w = 2.0 * M_PI * hz / fs, c1 = cos(w), s1 = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nr = f->b0 + f->b1 * c1 + f->b2 * c2, ni = -(f->b1 * s1 + f->b2 * s2);
    double dr = 1.0 + f->a1 * c1 + f->a2 * c2, di = -(f->a1 * s1 + f->a2 * s2);
    double num = nr * nr + ni * ni, den = dr * dr + di * di;
    return (float)(10.0 * log10((num + 1e-30) / (den + 1e-30)));
}

static double bessel_i0(double x)
{
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 60; ++k) {
        double h = x / (2.0 * k);
        t *= h * h;
        s += t;
        if (t < 1e-14 * s) break;
    }
    return s;
}

/* A Kaiser-windowed sinc low-pass of n taps, cut-off fc cycles a sample, DC gain `gain`. */
static void kaiser_lowpass(float *h, int n, double fc, double beta, double gain)
{
    double m = (n - 1) / 2.0, sum = 0.0, i0b = bessel_i0(beta);
    double tmp[128];
    for (int i = 0; i < n; ++i) {
        double t = i - m, s = t == 0.0 ? 2.0 * fc : sin(2.0 * M_PI * fc * t) / (M_PI * t);
        double r = t / (m + 0.5);
        double w = bessel_i0(beta * sqrt(r * r < 1.0 ? 1.0 - r * r : 0.0)) / i0b;
        tmp[i] = s * w;
        sum += tmp[i];
    }
    for (int i = 0; i < n; ++i) h[i] = (float)(tmp[i] * gain / sum);
}

void talk_dec_init(talk_dec_t *d)
{
    memset(d, 0, sizeof *d);
    kaiser_lowpass(d->h, TALK_DEC_TAPS, 3600.0 / TALK_MIC_RATE, 6.0, 1.0 / 32768.0);
}

int talk_dec_run(talk_dec_t *d, const int16_t *in, int n, float *out)
{
    int k = 0;
    for (int i = 0; i < n; ++i) {
        d->pos = (d->pos == 0 ? TALK_DEC_TAPS : d->pos) - 1;   /* the newest at the lowest index */
        d->x[d->pos] = d->x[d->pos + TALK_DEC_TAPS] = (float)in[i];
        if (++d->phase < TALK_MIC_RATE / TALK_RATE) continue;
        d->phase = 0;
        const float *w = d->x + d->pos;
        float acc = 0.0f;
        for (int t = 0; t < TALK_DEC_TAPS; ++t) acc += d->h[t] * w[t];
        out[k++] = acc;
    }
    return k;
}

void talk_half_init(talk_half_t *d)
{
    enum { TAPS = 4 * TALK_HALF_SIDE - 1 };
    float h[TAPS];
    memset(d, 0, sizeof *d);
    kaiser_lowpass(h, TAPS, 0.25, 6.0, 1.0 / 32768.0);
    d->mid = h[TAPS / 2];
    for (int k = 0; k < TALK_HALF_SIDE; ++k) d->h[k] = h[TAPS / 2 + 1 + 2 * k];
}

int talk_half_run(talk_half_t *d, const int16_t *in, int n, float *out)
{
    enum { LEN = 4 * TALK_HALF_SIDE, MID = LEN / 2 - 1 };
    int k = 0;
    for (int i = 0; i < n; ++i) {
        d->pos = (d->pos == 0 ? LEN : d->pos) - 1;             /* the newest at the lowest index */
        d->x[d->pos] = d->x[d->pos + LEN] = (float)in[i];
        d->odd = !d->odd;
        if (d->odd) continue;
        const float *a = d->x + d->pos + MID - 1, *b = a + 2;  /* the middle one's neighbours, and outwards */
        float acc = d->mid * a[1];
        for (int t = 0; t < TALK_HALF_SIDE; ++t, a -= 2, b += 2) acc += d->h[t] * (*a + *b);
        out[k++] = acc;
    }
    return k;
}

/* ------------------------------------------------------------ the TX chain */
/* One pole's coefficient for a time constant of ms at rate. */
static float pole(float ms, float rate) { return 1.0f - expf(-1000.0f / (ms * rate)); }

/* Above 0.7 the peaks bend over towards 0.97, never reaching it: a shout is rounded, not cut. */
static inline float soft_limit(float z)
{
    float a = z < 0.0f ? -z : z;
    if (a <= 0.7f) return z;
    float y = 0.7f + 0.27f * tanhf((a - 0.7f) / 0.27f);
    return z < 0.0f ? -y : y;
}

void talk_tx_init(talk_tx_t *t)
{
    memset(t, 0, sizeof *t);
    talk_dec_init(&t->dec);
    talk_bq_hpf(&t->hpf, TALK_RATE, 300.0f, 0.707f);
    /* the Recon's microphone in its case, as heard over the air (the overs the app kept): its
     * energy round 500 Hz, the consonants' 2 to 3.4 kHz 11 to 23 dB under it. Less boom, and the
     * consonants' band lifted (a shelf from 2.2 kHz: +2 dB at 2 kHz, +5 at 2.8, +6 at 3.4, 1 kHz
     * left as it was); levelled after, so the voice's loudness stays the target's */
    talk_bq_peak(&t->boom, TALK_RATE, 450.0f, 1.0f, -3.0f);
    talk_bq_hshelf(&t->pres, TALK_RATE, 2200.0f, 1.0f, 6.0f);
    t->gain = 8.0f;                          /* +18 dB to start: a voice at a hand's length */
    t->e2 = (TALK_TX_TARGET / 8.0f) * (TALK_TX_TARGET / 8.0f);   /* the level that gain is right for */
    t->xg = 0.1f;
}

int talk_tx_run(talk_tx_t *t, const int16_t *mic, int n, int16_t *out)
{
    float buf[256 / (TALK_MIC_RATE / TALK_RATE) + 4];
    const float att = pole(40.0f, TALK_RATE), rel = pole(300.0f, TALK_RATE);
    const float fatt = pole(2.0f, TALK_RATE), frel = pole(60.0f, TALK_RATE);
    const float gdown = pole(20.0f, TALK_RATE), gup = pole(400.0f, TALK_RATE);
    const float xopen = pole(3.0f, TALK_RATE), xclose = pole(150.0f, TALK_RATE);
    int k = 0, cnt = 0;
    float sum = 0.0f, pk = 0.0f;
    for (int off = 0; off < n; off += 256) {
        int m = n - off < 256 ? n - off : 256;
        int got = talk_dec_run(&t->dec, mic + off, m, buf);
        for (int i = 0; i < got; ++i) {
            float y = talk_bq_run(&t->pres, talk_bq_run(&t->boom, talk_bq_run(&t->hpf, buf[i])));
            float p = y * y, a = y < 0.0f ? -y : y;
            t->fenv += (a > t->fenv ? fatt : frel) * (a - t->fenv);
            t->open = t->fenv > TALK_TX_GATE * 1.4f;   /* a peak follower reads about 1.4x the RMS */
            /* the level is the speech's: followed only while the gate is open, over about a
             * syllable, so neither the gaps nor a pitch period's peaks move it much */
            if (t->open) t->e2 += (p > t->e2 ? att : rel) * (p - t->e2);
            if (t->open) {                       /* speech: level it; the gaps keep the gain they had */
                float env = sqrtf(t->e2), want = env > 1e-7f ? TALK_TX_TARGET / env : TALK_TX_GMAX;
                if (want > TALK_TX_GMAX) want = TALK_TX_GMAX;
                if (want < 0.25f) want = 0.25f;
                t->gain += (want < t->gain ? gdown : gup) * (want - t->gain);
            }
            /* the gate: shut, the room goes down by 20 dB; it opens in 3 ms and shuts over 150 */
            float xw = t->open ? 1.0f : 0.1f;
            t->xg += (xw > t->xg ? xopen : xclose) * (xw - t->xg);
            float z = soft_limit(y * t->gain * t->xg);
            int v = (int)lrintf(z * 32767.0f);
            out[k++] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
            sum += p;
            if (a > pk) pk = a;
            cnt++;
        }
    }
    if (cnt) {
        t->level = sqrtf(sum / cnt);
        t->peak = pk;
    }
    return k;
}

/* ------------------------------------------------------------ the TX chain at 16 kHz */
#define WIDE_LEAST  0.0004f                  /* a room is never taken to be quieter: about -68 dBFS */
#define BLOCKS      ((float)TALK_WIDE_RATE / TALK_WIDE_BLK)   /* a second */

void talk_wide_init(talk_wide_t *t)
{
    memset(t, 0, sizeof *t);
    talk_half_init(&t->dec);
    talk_bq_hpf(&t->hpf, TALK_WIDE_RATE, 300.0f, 0.707f);
    talk_bq_peak(&t->boom, TALK_WIDE_RATE, 450.0f, 1.0f, -3.0f);      /* the microphone voiced, as talk_tx_init has it */
    talk_bq_hshelf(&t->pres, TALK_WIDE_RATE, 2200.0f, 1.0f, 6.0f);
    talk_bq_hpf(&t->high, TALK_WIDE_RATE, 1800.0f, 0.707f);
    for (int b = 0; b < 3; ++b) {
        t->room[b].now = 1.0f;
        for (int i = 0; i < 4; ++i) t->room[b].low[i] = 1.0f;
    }
    t->room[0].low[2] = t->room[1].low[2] = WIDE_LEAST * WIDE_LEAST;   /* for its first second a quiet one: nothing said is taken for it */
    t->blocks = -10;                         /* the filters fill up */
    t->gain = 8.0f;
    t->e2 = (TALK_TX_TARGET / 8.0f) * (TALK_TX_TARGET / 8.0f);
    t->xg = 0.1f;
}

/* How far the band stands over its room (as amplitudes go), p what it has in this block. */
static float over_room(talk_room_t *r, float p, float up, float down, const talk_wide_t *t, bool turn)
{
    r->env += (p > r->env ? up : down) * (p - r->env);
    if (t->blocks < 0) r->env = p;
    else if (r->env < r->now) r->now = r->env;
    float low = r->now;
    for (int i = 0; i < 4; ++i)
        if (r->low[i] < low) low = r->low[i];
    if (turn) {
        r->low[t->part] = r->now;
        r->now = r->env;
    }
    r->quiet = low < WIDE_LEAST * WIDE_LEAST ? WIDE_LEAST * WIDE_LEAST : low;
    return sqrtf(r->env / r->quiet);
}

/* A block is full (p its power, ph what of it is over 1.8 kHz): the gate, the level, and the voice of 8 ms ago out. */
static void wide_block(talk_wide_t *t, float p, float ph, int16_t *out)
{
    const bool turn = ++t->blocks >= TALK_WIDE_PART;
    if (turn) {
        t->blocks = 0;
        t->part = (t->part + 1) & 3;
    }
    const float up = pole(4.0f, BLOCKS), down = pole(16.0f, BLOCKS), slow = pole(50.0f, BLOCKS);
    const float all = (over_room(&t->room[0], p, up, down, t, turn) - 1.35f) / 0.65f;    /* shut to 2.6 dB over the room, */
    const float high = (over_room(&t->room[1], ph, up, down, t, turn) - 1.25f) / 0.35f;  /* open from 6 on; 2 and 4 up there */
    float z = all > high ? all : high;
    z = z < 0.0f ? 0.0f : z > 1.0f ? 1.0f : z;
    /* shut it takes 20 dB; less where the voice hardly stands over the room, whose soft sounds are under it then: 15 dB
     * with 10 between the two, 10 with 5 */
    float shut = 0.8f * sqrtf(t->room[0].quiet / (t->e2 + 1e-12f));
    shut = shut < 0.1f ? 0.1f : shut > 1.0f ? 1.0f : shut;
    float xw = shut + (1.0f - shut) * z;
    if (z > 0.5f) {
        t->held = (int)(0.060f * BLOCKS);
    } else if (t->held > 0) {
        --t->held;
        if (xw < t->xg) xw = t->xg;
    }
    /* the level, and the gain for it, as talk_tx_run has them: up with anything that opens the gate, but down only with
     * a voice, for a room alone opens it too now and then, and would be made as loud as one. Over 50 ms a room hardly
     * moves: what stands 6 dB over its quietest there is no room */
    const bool said = over_room(&t->room[2], p, slow, slow, t, turn) > 2.0f;
    t->open = z >= 1.0f;
    if (t->open && (said || p > t->e2)) {
        t->e2 += pole(p > t->e2 ? 40.0f : 300.0f, BLOCKS) * (p - t->e2);
        float env = sqrtf(t->e2), want = env > 1e-7f ? TALK_TX_TARGET / env : TALK_TX_GMAX;
        if (want > TALK_TX_GMAX) want = TALK_TX_GMAX;
        if (want < 0.25f) want = 0.25f;
        t->gain += pole(want < t->gain ? 20.0f : 400.0f, BLOCKS) * (want - t->gain);
    }
    t->xg += pole(xw > t->xg ? 2.0f : 40.0f, BLOCKS) * (xw - t->xg);
    const float g = t->gain * t->xg, step = (g - t->g) / TALK_WIDE_BLK;
    for (int i = 0; i < TALK_WIDE_BLK; ++i) {
        const float y = t->late[t->at];
        t->late[t->at] = t->y[i];
        t->at = (t->at + 1) % TALK_WIDE_LATE;
        t->g += step;
        out[i] = (int16_t)lrintf(soft_limit(y * t->g) * 32767.0f);
    }
    t->g = g;
}

int talk_wide_run(talk_wide_t *t, const int16_t *mic, int n, int16_t *out)
{
    float buf[64 + 1], sum = 0.0f, pk = 0.0f;
    int k = 0, cnt = 0;
    for (int off = 0; off < n; off += 128) {
        const int got = talk_half_run(&t->dec, mic + off, n - off < 128 ? n - off : 128, buf);
        for (int i = 0; i < got; ++i) {
            const float y = talk_bq_run(&t->pres, talk_bq_run(&t->boom, talk_bq_run(&t->hpf, buf[i])));
            const float a = y < 0.0f ? -y : y, hi = talk_bq_run(&t->high, y);
            t->y[t->ny++] = y;
            t->p += y * y;
            t->ph += hi * hi;
            sum += y * y;
            if (a > pk) pk = a;
            if (t->ny < TALK_WIDE_BLK) continue;
            wide_block(t, t->p / TALK_WIDE_BLK, t->ph / TALK_WIDE_BLK, out + k);
            k += TALK_WIDE_BLK;
            t->ny = 0;
            t->p = t->ph = 0.0f;
        }
        cnt += got;
    }
    if (cnt) {
        t->level = sqrtf(sum / cnt);
        t->peak = pk;
    }
    return k;
}

/* ------------------------------------------------------------ the floor */
void talk_floor_init(talk_floor_t *f, const uint8_t self[3], uint8_t sess0)
{
    memset(f, 0, sizeof *f);
    memcpy(f->self, self, 3);
    f->state = TALK_IDLE;
    f->tx_sess = sess0;
}

bool talk_floor_ptt(talk_floor_t *f, bool down, uint32_t now)
{
    (void)now;
    if (down == f->ptt) return false;
    f->ptt = down;
    if (!down) {
        f->refused = false;
        if (f->state == TALK_TX) f->state = TALK_IDLE;
        else if (f->state == TALK_BUSY) f->state = TALK_RX;
        return false;
    }
    if (f->state == TALK_RX) {                       /* someone has the floor: refused */
        f->state = TALK_BUSY;
        f->refused = true;
        return false;
    }
    if (f->state != TALK_IDLE || f->refused) return false;
    f->state = TALK_TX;
    f->tx_sess++;
    f->tx_seq = 0;
    return true;
}

/* The floor's over is done: free, and its stragglers known for what they are. */
static void floor_free(talk_floor_t *f)
{
    f->done = true;
    memcpy(f->done_id, f->rx_id, 3);
    f->done_sess = f->rx_sess;
    if (f->state == TALK_BUSY) f->refused = true;    /* still held: refused until let go */
    f->state = TALK_IDLE;
}

static void floor_take(talk_floor_t *f, const uint8_t id[3], uint8_t sess, uint16_t seq, bool end, uint32_t now)
{
    memcpy(f->rx_id, id, 3);
    f->rx_sess = sess;
    f->rx_seq = seq;
    f->rx_last_ms = now;
    f->rx_ended = end;
}

int talk_floor_rx(talk_floor_t *f, const uint8_t id[3], uint8_t sess, uint16_t seq, bool end, uint32_t now)
{
    if (f->state == TALK_TX) {
        /* both on the air: whoever started first keeps it. Their frame's number less ours is how
         * many frames earlier they began; within one either way it is a tie, the lower id keeps it. */
        int d = (int)seq - (int)f->tx_seq;
        bool theirs = d > 1 || (d >= -1 && memcmp(id, f->self, 3) < 0);
        if (!theirs || end) return TALK_RX_IGNORE;
        floor_take(f, id, sess, seq, end, now);
        f->state = TALK_BUSY;                          /* the button is held: refused from here */
        f->refused = true;
        return TALK_RX_YIELD;
    }
    if (f->state == TALK_IDLE) {
        if (f->done && f->done_sess == sess && memcmp(id, f->done_id, 3) == 0) return TALK_RX_IGNORE;
        if (end && seq == 0) return TALK_RX_IGNORE;    /* an over that was only its END: nothing to play */
        floor_take(f, id, sess, seq, end, now);
        if (f->ptt) {                                  /* held (and refused): it stays refused */
            f->state = TALK_BUSY;
            f->refused = true;
        } else {
            f->state = TALK_RX;
        }
        return TALK_RX_PLAY;
    }
    /* RX or BUSY: only the floor's talker */
    if (memcmp(id, f->rx_id, 3) != 0) return TALK_RX_IGNORE;
    if (sess != f->rx_sess) {                          /* the same talker, a new over */
        floor_take(f, id, sess, seq, end, now);
        return TALK_RX_PLAY;
    }
    f->rx_seq = seq;
    f->rx_last_ms = now;
    if (end) f->rx_ended = true;
    return TALK_RX_PLAY;
}

void talk_floor_tick(talk_floor_t *f, uint32_t now)
{
    if (f->state != TALK_RX && f->state != TALK_BUSY) return;
    if (f->rx_ended || now - f->rx_last_ms > TALK_RX_TIMEOUT_MS) floor_free(f);
}

/* ------------------------------------------------------------ the over's numbers */
void talk_seen_start(talk_seen_t *w, uint16_t seq)
{
    w->next = seq;
    w->bits = 0;
}

int talk_seen_add(talk_seen_t *w, uint16_t seq, int *gap)
{
    int16_t ahead = (int16_t)(seq - w->next);        /* 0: the next one */
    *gap = 0;
    if (ahead >= 0) {
        int sh = ahead + 1;
        w->bits = sh >= 32 ? 1u : (w->bits << sh) | 1u;
        w->next = (uint16_t)(seq + 1);
        *gap = ahead;
        return TALK_SEEN_NEW;
    }
    int back = -ahead - 1;                           /* 0: the newest */
    if (back >= 32 || (w->bits & (1u << back))) return TALK_SEEN_COPY;
    w->bits |= 1u << back;
    return TALK_SEEN_LATE;
}
