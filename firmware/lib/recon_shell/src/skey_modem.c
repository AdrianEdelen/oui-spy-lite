/* skey_modem.c - a short code by sound (skey_modem.h): tones out, frames in. */
#include "skey_modem.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ the tones */

/* The preamble's tones: banks 0 0 1 1 0 0 1 1, the two of a bank in a row far apart (the second
 * never where the room still rings with the first), no tone twice. */
static const uint8_t k_pre[SKEY_PRE] = { 1, 6, 10, 13, 7, 0, 12, 11 };

float skey_tone_hz(int tone) { return (float)(SKEY_BIN0 + tone) * ((float)SKEY_RATE / SKEY_WIN); }

static int gray(int v) { return v ^ (v >> 1); }
static int ungray(int g) { return g ^ (g >> 1) ^ (g >> 2); }   /* 3 bits */

/* ------------------------------------------------------------------ the code */

#define G1 0171   /* 1111001 */
#define G2 0133   /* 1011011 */
#define NSTEP (SKEY_INFO_BITS + 6)   /* 110: the info bits and the tail */
#define NBITS (SKEY_DATA_SYMS * 3)   /* 222 */
#define ILV_MUL 31                   /* coded bit c goes to (31 c) mod 222: c and c+1 ten symbols apart */
#define ILV_INV 43                   /* 31 * 43 = 1333 = 6 * 222 + 1 */

static int parity7(unsigned v)
{
    v &= 0x7f;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (int)(v & 1);
}

uint16_t skey_crc16(const uint8_t *p, int n)
{
    uint16_t c = 0xFFFF;
    for (int i = 0; i < n; ++i) {
        c ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; ++b) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

/* The 104 info bits (payload then CRC, MSB first). */
static void info_bits(const uint8_t payload[SKEY_PAYLOAD], uint8_t bits[SKEY_INFO_BITS])
{
    uint8_t b[SKEY_PAYLOAD + 2];
    memcpy(b, payload, SKEY_PAYLOAD);
    uint16_t c = skey_crc16(payload, SKEY_PAYLOAD);
    b[SKEY_PAYLOAD] = (uint8_t)(c >> 8);
    b[SKEY_PAYLOAD + 1] = (uint8_t)c;
    for (int i = 0; i < SKEY_INFO_BITS; ++i) bits[i] = (b[i >> 3] >> (7 - (i & 7))) & 1;
}

/* Info bits (and the six-bit tail) into the coded bits, two a step. */
static void conv(const uint8_t *in, int n, uint8_t *out)
{
    unsigned st = 0;
    for (int i = 0; i < n + 6; ++i) {
        unsigned u = i < n ? in[i] : 0;
        unsigned reg = (st << 1 | u) & 0x7f;
        out[2 * i] = (uint8_t)parity7(reg & G1);
        out[2 * i + 1] = (uint8_t)parity7(reg & G2);
        st = reg & 0x3f;
    }
}

void skey_fec_encode(const uint8_t payload[SKEY_PAYLOAD], uint8_t bits[NBITS])
{
    uint8_t info[SKEY_INFO_BITS], coded[SKEY_CODED_BITS];
    info_bits(payload, info);
    conv(info, SKEY_INFO_BITS, coded);
    for (int c = 0; c < NBITS; ++c) bits[(ILV_MUL * c) % NBITS] = c < SKEY_CODED_BITS ? coded[c] : 0;
}

void skey_encode(const uint8_t payload[SKEY_PAYLOAD], uint8_t tones[SKEY_SYMS])
{
    uint8_t bits[NBITS];
    skey_fec_encode(payload, bits);
    memcpy(tones, k_pre, SKEY_PRE);
    for (int s = 0; s < SKEY_DATA_SYMS; ++s) {
        int v = bits[3 * s] << 2 | bits[3 * s + 1] << 1 | bits[3 * s + 2];
        tones[SKEY_PRE + s] = (uint8_t)((s & 1) * SKEY_BANK + gray(v));
    }
}

/* Soft Viterbi over the 110 steps (llr: a coded bit's, positive for a 0), the path ending in state 0;
 * the decided info bits into out. Its path metrics and decisions in w. */
static void viterbi(skey_work_t *w, const float *llr, uint8_t *out)
{
    float *pm = w->pm, *np = w->np;
    uint64_t *dec = w->dec;
    for (int s = 0; s < 64; ++s) pm[s] = s ? -1e30f : 0.0f;
    for (int i = 0; i < NSTEP; ++i) {
        float l1 = llr[2 * i], l2 = llr[2 * i + 1];
        uint64_t d = 0;
        for (int ns = 0; ns < 64; ++ns) {
            unsigned u = ns & 1;
            float best = -1e30f;
            int bb = 0;
            for (int b = 0; b < 2; ++b) {
                unsigned ps = (unsigned)(ns >> 1) | (unsigned)b << 5;
                unsigned reg = (ps << 1 | u) & 0x7f;
                float m = pm[ps] + (parity7(reg & G1) ? -l1 : l1) + (parity7(reg & G2) ? -l2 : l2);
                if (m > best) {
                    best = m;
                    bb = b;
                }
            }
            np[ns] = best;
            if (bb) d |= (uint64_t)1 << ns;
        }
        dec[i] = d;
        memcpy(pm, np, sizeof w->pm);
    }
    unsigned s = 0;
    for (int i = NSTEP - 1; i >= 0; --i) {
        out[i] = (uint8_t)(s & 1);
        unsigned b = (unsigned)(dec[i] >> s) & 1;
        s = (s >> 1) | b << 5;
    }
}

static bool fec_decode(skey_work_t *w, const float llr[NBITS], uint8_t payload[SKEY_PAYLOAD], int *fixed)
{
    float *cl = w->cl;
    for (int c = 0; c < SKEY_CODED_BITS; ++c) cl[c] = llr[(ILV_MUL * c) % NBITS];
    uint8_t *info = w->info;
    viterbi(w, cl, info);
    uint8_t b[SKEY_PAYLOAD + 2];
    memset(b, 0, sizeof b);
    for (int i = 0; i < SKEY_INFO_BITS; ++i) b[i >> 3] |= (uint8_t)(info[i] << (7 - (i & 7)));
    uint16_t c = skey_crc16(b, SKEY_PAYLOAD);
    if (b[SKEY_PAYLOAD] != (uint8_t)(c >> 8) || b[SKEY_PAYLOAD + 1] != (uint8_t)c) return false;
    memcpy(payload, b, SKEY_PAYLOAD);
    if (fixed) {
        uint8_t *again = w->again;
        skey_fec_encode(payload, again);
        int n = 0;
        for (int i = 0; i < NBITS; ++i) {
            int cc = (ILV_INV * i) % NBITS;   /* the coded bit at stream position i */
            if (cc < SKEY_CODED_BITS && (llr[i] < 0) != (again[i] != 0)) ++n;
        }
        *fixed = n;
    }
    return true;
}

bool skey_fec_decode(const float llr[NBITS], uint8_t payload[SKEY_PAYLOAD], int *fixed)
{
    skey_work_t w;   /* (the tests': the receiver's is its own, skey_rx_t) */
    return fec_decode(&w, llr, payload, fixed);
}

/* ------------------------------------------------------------------ the receiver */

void skey_rx_init(skey_rx_t *rx)
{
    memset(rx, 0, sizeof *rx);
    rx->syncMin = SKEY_SYNC_MIN;
    /* e^{-i 2 pi m / 512}: the receiver's own (a board holds none of this while nothing listens) */
    for (int m = 0; m < SKEY_WIN; ++m) {
        double a = 2.0 * 3.14159265358979323846 * m / SKEY_WIN;
        rx->tw[m][0] = (float)cos(a);
        rx->tw[m][1] = (float)-sin(a);
    }
}

bool skey_rx_busy(const skey_rx_t *rx)
{
    for (int i = 0; i < SKEY_DEC; ++i)
        if (rx->dec[i].used) return true;
    return rx->peak;
}

/* log I0(x), x >= 0 (Abramowitz and Stegun 9.8.1 and 9.8.2). */
static float logI0(float x)
{
    if (x < 3.75f) {
        float t = x / 3.75f;
        t *= t;
        return logf(1.0f + t * (3.5156229f + t * (3.0899424f + t * (1.2067492f + t * (0.2659732f + t * (0.0360768f + t * 0.0045813f))))));
    }
    float t = 3.75f / x;
    float p = 0.39894228f + t * (0.01328592f + t * (0.00225319f + t * (-0.00157565f + t * (0.00916281f + t * (-0.02057706f + t * (0.02635537f + t * (-0.01647633f + t * 0.00392377f)))))));
    return x - 0.5f * logf(x) + logf(p);
}

static float median(float *v, int n)
{
    for (int i = 1; i < n; ++i) {   /* insertion sort: n is at most 74 */
        float x = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > x) {
            v[j + 1] = v[j];
            --j;
        }
        v[j + 1] = x;
    }
    return n ? (n & 1 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2])) : 0.0f;
}

/* A data symbol's noise in one bin: the mean of its bank's six smallest energies, over what that
 * mean is for exponential noise alone (0.594 of it). */
static float sym_noise(const float e[SKEY_BANK], float *top)
{
    float v[SKEY_BANK];
    memcpy(v, e, sizeof v);
    median(v, SKEY_BANK);   /* (sorts) */
    float s = 0;
    for (int i = 0; i < SKEY_BANK - 2; ++i) s += v[i];
    *top = v[SKEY_BANK - 1];
    return s / (SKEY_BANK - 2) / 0.594f;
}

static int loudest(const float e[SKEY_BANK])
{
    int b = 0;
    for (int k = 1; k < SKEY_BANK; ++k)
        if (e[k] > e[b]) b = k;
    return b;
}

static bool decode(skey_rx_t *rx, const skey_dec_t *d, skey_frame_t *f)
{
    skey_work_t *w = &rx->w;
    float *nz = w->nz, *sig = w->sig, *tmp = w->tmp;
    for (int s = 0; s < SKEY_DATA_SYMS; ++s) {
        float top;
        nz[s] = sym_noise(d->e[s], &top);
        sig[s] = top - nz[s];
        if (sig[s] < 0) sig[s] = 0;
    }
    memcpy(tmp, nz, sizeof w->tmp);
    float nMed = median(tmp, SKEY_DATA_SYMS);
    memcpy(tmp, sig, sizeof w->tmp);
    float a2 = median(tmp, SKEY_DATA_SYMS);
    if (!(a2 > 0) || !(nMed > 0)) return false;
    float a = sqrtf(a2);

    /* Echo. In a live room a tone rings on after it stops, so two symbols later (its bank's next
     * turn) its bin still holds some of it, and past a metre or so that can outweigh the new tone.
     * Each bin's echo is foretold from what it held two symbols back: rho2 of it, rho2 the frame's
     * median ratio, over the symbols whose loudest bin changed, of the old loudest bin now to then
     * (noise off both). Out of doors or close up rho2 comes out about 0 and this changes nothing. */
    int nr = 0;
    for (int s = 2; s < SKEY_DATA_SYMS; ++s) {
        int a0 = loudest(d->e[s - 2]), a1 = loudest(d->e[s]);
        if (a0 == a1) continue;
        float then = d->e[s - 2][a0] - nz[s - 2], now = d->e[s][a0] - nz[s];
        if (then <= 0) continue;
        tmp[nr++] = now > 0 ? now / then : 0;
    }
    float rho2 = nr >= 8 ? median(tmp, nr) : 0;
    if (rho2 > 1) rho2 = 1;

    float *llr = w->llr;
    for (int s = 0; s < SKEY_DATA_SYMS; ++s) {
        float n0 = nz[s] > 0.25f * nMed ? nz[s] : 0.25f * nMed;
        float m[SKEY_BANK];
        /* each bin's log likelihood ratio, tone there or not, its noise its own: the echo foretold
         * on top of the symbol's floor (a loud bin that was loud before earns less) */
        for (int k = 0; k < SKEY_BANK; ++k) {
            float echo = s >= 2 ? rho2 * (d->e[s - 2][k] - nz[s - 2]) : 0;
            float nk = n0 + (echo > 0 ? echo : 0);
            m[k] = -a2 / nk + logI0(2.0f * a * sqrtf(d->e[s][k]) / nk);
        }
        for (int j = 0; j < 3; ++j) {
            float b0 = -1e30f, b1 = -1e30f;
            for (int k = 0; k < SKEY_BANK; ++k) {
                int bit = (ungray(k) >> (2 - j)) & 1;
                if (bit) { if (m[k] > b1) b1 = m[k]; }
                else if (m[k] > b0) b0 = m[k];
            }
            float l = b0 - b1;
            llr[3 * s + j] = l > 60.0f ? 60.0f : l < -60.0f ? -60.0f : l;
        }
    }
    if (!fec_decode(w, llr, f->payload, &f->fixed)) return false;
    f->level_db = 20.0f * log10f(a / (SKEY_WIN / 2) / 32767.0f);
    f->snr_db = 10.0f * log10f(a2 / nMed);
    f->sync = d->sync;
    return true;
}

/* The preamble's score with its first symbol at sub-block m0: each symbol's log likelihood ratio,
 * its tone's energy over the mean of the rest of its bank, held to [-3, 6] (one loud click is one
 * symbol's worth at most). */
static float pre_score(const skey_rx_t *rx, uint32_t m0)
{
    float sc = 0;
    for (int p = 0; p < SKEY_PRE; ++p) {
        const float *e = rx->e[(m0 + (uint32_t)(SKEY_SLOT_SUBS * p + SKEY_GUARD_SUBS)) % SKEY_RING];
        int t = k_pre[p], b0 = t & ~(SKEY_BANK - 1);
        float rest = 0;
        for (int k = b0; k < b0 + SKEY_BANK; ++k)
            if (k != t) rest += e[k];
        rest /= SKEY_BANK - 1;
        float tiny = 1e-9f * (e[t] + rest) + 1e-3f;
        float l = logf((e[t] + tiny) / (rest + tiny));
        sc += l < -3.0f ? -3.0f : l > 6.0f ? 6.0f : l;
    }
    return sc;
}

static void start_dec(skey_rx_t *rx, uint32_t m0, float sync)
{
    for (int i = 0; i < SKEY_DEC; ++i)
        if (rx->dec[i].used && rx->dec[i].m0 == m0) return;
    for (int i = 0; i < SKEY_DEC; ++i) {
        if (rx->dec[i].used) continue;
        rx->dec[i].used = true;
        rx->dec[i].m0 = m0;
        rx->dec[i].sync = sync;
        rx->dec[i].got = 0;
        rx->syncs++;
        return;
    }
}

/* A sub-block complete: the newest window's energies, the preamble looked for, the frames being
 * read fed; frames out into out (room for max - *nout more). */
static void sub_done(skey_rx_t *rx, skey_frame_t *out, int max, int *nout)
{
    int slot = (int)(rx->sub % SKEY_WIN_SUBS);
    memcpy(rx->s[slot], rx->acc, sizeof rx->acc);
    memset(rx->acc, 0, sizeof rx->acc);
    rx->sub++;
    if (rx->sub < SKEY_WIN_SUBS) return;
    uint32_t w = rx->sub - SKEY_WIN_SUBS;   /* the newest window's first sub-block */
    float *e = rx->e[w % SKEY_RING];
    for (int t = 0; t < SKEY_TONES; ++t) {
        float re = 0, im = 0;
        for (int j = 0; j < SKEY_WIN_SUBS; ++j) {
            re += rx->s[j][t][0];
            im += rx->s[j][t][1];
        }
        e[t] = re * re + im * im;
    }
    /* the frames being read: the symbol whose window this is */
    for (int i = 0; i < SKEY_DEC; ++i) {
        skey_dec_t *d = &rx->dec[i];
        if (!d->used) continue;
        uint32_t want = d->m0 + (uint32_t)(SKEY_SLOT_SUBS * (SKEY_PRE + d->got) + SKEY_GUARD_SUBS);
        if (w != want) continue;
        int b0 = (d->got & 1) * SKEY_BANK;
        memcpy(d->e[d->got], e + b0, sizeof d->e[0]);
        if (++d->got < SKEY_DATA_SYMS) continue;
        d->used = false;
        skey_frame_t f;
        if (decode(rx, d, &f)) {
            f.end = (d->m0 + (uint32_t)(SKEY_SLOT_SUBS * SKEY_SYMS)) * SKEY_SUB;
            rx->frames++;
            if (*nout < max) out[(*nout)++] = f;
        } else {
            rx->bad++;
        }
    }
    /* the preamble: the hypothesis whose last symbol's window is the newest */
    uint32_t last = (uint32_t)(SKEY_SLOT_SUBS * (SKEY_PRE - 1) + SKEY_GUARD_SUBS);
    if (w < last) return;
    uint32_t m0 = w - last;
    float sc = pre_score(rx, m0);
    if (!rx->peak) {
        if (sc < rx->syncMin || m0 < rx->quietUntil) return;
        rx->peak = true;
        rx->peakM0 = m0;
        rx->peakN = 0;
    }
    rx->peakScore[rx->peakN++] = sc;
    if (rx->peakN < 8) return;
    /* the neighbourhood seen: the plateau within 2 of its best, its middle (the earlier of two) */
    rx->peak = false;
    int bi = 0;
    for (int i = 1; i < 8; ++i)
        if (rx->peakScore[i] > rx->peakScore[bi]) bi = i;
    int lo = bi, hi = bi;
    while (lo > 0 && rx->peakScore[lo - 1] >= rx->peakScore[bi] - 2.0f) --lo;
    while (hi < 7 && rx->peakScore[hi + 1] >= rx->peakScore[bi] - 2.0f) ++hi;
    uint32_t at = rx->peakM0 + (uint32_t)((lo + hi) / 2);
    start_dec(rx, at, rx->peakScore[bi]);
    rx->quietUntil = at + SKEY_SLOT_SUBS * 4;   /* this preamble's own echoes: not a second start */
}

int skey_rx_feed(skey_rx_t *rx, const int16_t *pcm, int n, skey_frame_t *out, int max)
{
    int nout = 0;
    for (int i = 0; i < n; ++i) {
        float x = (float)pcm[i];
        unsigned ph = rx->n & (SKEY_WIN - 1);
        for (int t = 0; t < SKEY_TONES; ++t) {
            unsigned m = ((unsigned)(SKEY_BIN0 + t) * ph) & (SKEY_WIN - 1);
            rx->acc[t][0] += x * rx->tw[m][0];
            rx->acc[t][1] += x * rx->tw[m][1];
        }
        rx->n++;
        if (++rx->fill == SKEY_SUB) {
            rx->fill = 0;
            sub_done(rx, out, max, &nout);
        }
    }
    return nout;
}
