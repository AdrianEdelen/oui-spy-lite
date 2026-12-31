/* mlkem768.c - ML-KEM-768 (FIPS 203) and the SHA3 / SHAKE it stands on (FIPS 202): mlkem768.h.
 *
 * The arithmetic follows the reference implementation's (signed 16-bit coefficients, Montgomery
 * multiplication, Barrett reduction, its table of the NTT's roots), checked against OpenSSL's
 * ML-KEM-768 by test/host/mlkem_test.cpp. */
#include "mlkem768.h"

#include <string.h>

#define Q 3329
#define KK 3
#define NN 256
#define POLYBYTES 384
#define VECBYTES (KK * POLYBYTES)   /* 1152 */
#define CTU (KK * 320)              /* 960: u, 10 bits a coefficient */
#define CTV 128                     /* v, 4 bits */

/* ------------------------------------------------------------------ Keccak (FIPS 202) */
#define ROL(a, n) (((a) << (n)) | ((a) >> (64 - (n))))

static const uint64_t RC[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL, 0x8000000080008000ULL, 0x000000000000808bULL,
    0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL, 0x0000000000000088ULL,
    0x0000000080008009ULL, 0x000000008000000aULL, 0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800aULL, 0x800000008000000aULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL,
};
static const uint8_t ROTC[24] = { 1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44 };
static const uint8_t PILN[24] = { 10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1 };

static void keccakf(uint64_t st[25])
{
    uint64_t bc[5], t;
    for (int round = 0; round < 24; ++round) {
        for (int i = 0; i < 5; ++i) bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];   /* theta */
        for (int i = 0; i < 5; ++i) {
            t = bc[(i + 4) % 5] ^ ROL(bc[(i + 1) % 5], 1);
            for (int j = 0; j < 25; j += 5) st[j + i] ^= t;
        }
        t = st[1];                                                                                       /* rho, pi */
        for (int i = 0; i < 24; ++i) {
            int j = PILN[i];
            bc[0] = st[j];
            st[j] = ROL(t, ROTC[i]);
            t = bc[0];
        }
        for (int j = 0; j < 25; j += 5) {                                                                /* chi */
            for (int i = 0; i < 5; ++i) bc[i] = st[j + i];
            for (int i = 0; i < 5; ++i) st[j + i] ^= ~bc[(i + 1) % 5] & bc[(i + 2) % 5];
        }
        st[0] ^= RC[round];                                                                              /* iota */
    }
}

static void k_absorb(uint64_t st[25], unsigned rate, unsigned *pos, const uint8_t *in, size_t n)
{
    unsigned p = *pos;
    while (n--) {
        st[p >> 3] ^= (uint64_t)*in++ << (8 * (p & 7));
        if (++p == rate) {
            keccakf(st);
            p = 0;
        }
    }
    *pos = p;
}

/* The padding (pad: 0x06 SHA3, 0x1F SHAKE) and the permutation: the state holds the first block out. */
static void k_finish(uint64_t st[25], unsigned rate, unsigned pos, uint8_t pad)
{
    st[pos >> 3] ^= (uint64_t)pad << (8 * (pos & 7));
    st[(rate - 1) >> 3] ^= (uint64_t)0x80 << (8 * ((rate - 1) & 7));
    keccakf(st);
}

static void k_out(const uint64_t st[25], uint8_t *out, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) out[i] = (uint8_t)(st[i >> 3] >> (8 * (i & 7)));
}

static void k_squeeze(uint64_t st[25], unsigned rate, uint8_t *out, size_t n)
{
    for (;;) {
        unsigned c = n < rate ? (unsigned)n : rate;
        k_out(st, out, c);
        out += c;
        n -= c;
        if (!n) return;
        keccakf(st);
    }
}

/* One hash of a || b. */
static void k_hash(uint64_t st[25], unsigned rate, uint8_t pad, const uint8_t *a, size_t an, const uint8_t *b, size_t bn, uint8_t *out,
                   size_t outLen)
{
    unsigned pos = 0;
    memset(st, 0, 25 * sizeof st[0]);
    k_absorb(st, rate, &pos, a, an);
    if (bn) k_absorb(st, rate, &pos, b, bn);
    k_finish(st, rate, pos, pad);
    k_squeeze(st, rate, out, outLen);
}

#define R_SHA3_256 136
#define R_SHA3_512 72
#define R_SHAKE128 168
#define R_SHAKE256 136

void mlkem_sha3_256(uint8_t out[32], const uint8_t *in, size_t n)
{
    uint64_t st[25];
    k_hash(st, R_SHA3_256, 0x06, in, n, NULL, 0, out, 32);
}
void mlkem_sha3_512(uint8_t out[64], const uint8_t *in, size_t n)
{
    uint64_t st[25];
    k_hash(st, R_SHA3_512, 0x06, in, n, NULL, 0, out, 64);
}
void mlkem_shake128(uint8_t *out, size_t outLen, const uint8_t *in, size_t n)
{
    uint64_t st[25];
    k_hash(st, R_SHAKE128, 0x1F, in, n, NULL, 0, out, outLen);
}
void mlkem_shake256(uint8_t *out, size_t outLen, const uint8_t *in, size_t n)
{
    uint64_t st[25];
    k_hash(st, R_SHAKE256, 0x1F, in, n, NULL, 0, out, outLen);
}

/* ------------------------------------------------------------------ the ring Z_q[X]/(X^256 + 1) */
#define QINV (-3327)   /* q^-1 mod 2^16 */

/* 17^bitrev7(i) * 2^16 mod q, centred: the reference implementation's table (the test makes it again). */
static const int16_t ZETAS[128] = {
    -1044, -758,  -359,  -1517, 1493,  1422,  287,   202,   -171,  622,   1577,  182,   962,   -1202, -1474, 1468,
    573,   -1325, 264,   383,   -829,  1458,  -1602, -130,  -681,  1017,  732,   608,   -1542, 411,   -205,  -1571,
    1223,  652,   -552,  1015,  -1293, 1491,  -282,  -1544, 516,   -8,    -320,  -666,  -1618, -1162, 126,   1469,
    -853,  -90,   -271,  830,   107,   -1421, -247,  -951,  -398,  961,   -1508, -725,  448,   -1065, 677,   -1275,
    -1103, 430,   555,   843,   -1251, 871,   1550,  105,   422,   587,   177,   -235,  -291,  -460,  1574,  1653,
    -246,  778,   1159,  -147,  -777,  1483,  -602,  1119,  -1590, 644,   -872,  349,   418,   329,   -156,  -75,
    817,   1097,  603,   610,   1322,  -1285, -1465, 384,   -1215, -136,  1218,  -1335, -874,  220,   -1187, -1659,
    -1185, -1530, -1278, 794,   -1510, -854,  -870,  478,   -108,  -308,  996,   991,   958,   -1460, 1522,  1628,
};

/* a * 2^-16 mod q, in (-q, q), for |a| < q * 2^15. */
static int16_t mont(int32_t a)
{
    int16_t t = (int16_t)((int16_t)a * QINV);   /* (a's low 16 bits: no overflow in the product) */
    return (int16_t)((a - (int32_t)t * Q) >> 16);
}

/* a mod q, centred: in -(q-1)/2 .. (q-1)/2. */
static int16_t barrett(int16_t a)
{
    const int32_t v = ((1 << 26) + Q / 2) / Q;
    int32_t t = (v * a + (1 << 25)) >> 26;
    return (int16_t)(a - t * Q);
}

static int16_t fqmul(int16_t a, int16_t b) { return mont((int32_t)a * b); }

static void poly_reduce(int16_t r[NN])
{
    for (int i = 0; i < NN; ++i) r[i] = barrett(r[i]);
}

static void poly_add(int16_t r[NN], const int16_t a[NN])
{
    for (int i = 0; i < NN; ++i) r[i] = (int16_t)(r[i] + a[i]);
}

/* The forward NTT, then reduced (in the reference: ntt + poly_reduce). */
static void poly_ntt(int16_t r[NN])
{
    int k = 1;
    for (int len = 128; len >= 2; len >>= 1)
        for (int start = 0; start < NN; start += 2 * len) {
            int16_t zeta = ZETAS[k++];
            for (int j = start; j < start + len; ++j) {
                int16_t t = fqmul(zeta, r[j + len]);
                r[j + len] = (int16_t)(r[j] - t);
                r[j] = (int16_t)(r[j] + t);
            }
        }
    poly_reduce(r);
}

/* The inverse NTT, times 2^16 (it undoes basemul's 2^-16). */
static void poly_invntt(int16_t r[NN])
{
    const int16_t f = 1441;   /* 2^32 / 128 mod q */
    int k = 127;
    for (int len = 2; len <= 128; len <<= 1)
        for (int start = 0; start < NN; start += 2 * len) {
            int16_t zeta = ZETAS[k--];
            for (int j = start; j < start + len; ++j) {
                int16_t t = r[j];
                r[j] = barrett((int16_t)(t + r[j + len]));
                r[j + len] = fqmul(zeta, (int16_t)(r[j + len] - t));
            }
        }
    for (int j = 0; j < NN; ++j) r[j] = fqmul(r[j], f);
}

/* acc += a o b in the NTT's domain (each product times 2^-16). */
static void basemul_acc(int16_t acc[NN], const int16_t a[NN], const int16_t b[NN])
{
    for (int i = 0; i < NN / 4; ++i) {
        int16_t z = ZETAS[64 + i];
        for (int h = 0; h < 2; ++h, z = (int16_t)-z) {
            const int16_t *x = a + 4 * i + 2 * h, *y = b + 4 * i + 2 * h;
            int16_t *r = acc + 4 * i + 2 * h;
            r[0] = (int16_t)(r[0] + fqmul(fqmul(x[1], y[1]), z) + fqmul(x[0], y[0]));
            r[1] = (int16_t)(r[1] + fqmul(x[0], y[1]) + fqmul(x[1], y[0]));
        }
    }
}

static void poly_tomont(int16_t r[NN])
{
    const int16_t f = (int16_t)((1ULL << 32) % Q);
    for (int i = 0; i < NN; ++i) r[i] = mont((int32_t)r[i] * f);
}

/* x in (-q, q) to 0 .. q-1, with no branch. */
static uint16_t canon(int16_t x) { return (uint16_t)(x + ((x >> 15) & Q)); }

static void poly_tobytes(uint8_t r[POLYBYTES], const int16_t a[NN])
{
    for (int i = 0; i < NN / 2; ++i) {
        uint16_t t0 = canon(a[2 * i]), t1 = canon(a[2 * i + 1]);
        r[3 * i] = (uint8_t)t0;
        r[3 * i + 1] = (uint8_t)(t0 >> 8 | t1 << 4);
        r[3 * i + 2] = (uint8_t)(t1 >> 4);
    }
}

static void poly_frombytes(int16_t r[NN], const uint8_t a[POLYBYTES])
{
    for (int i = 0; i < NN / 2; ++i) {
        r[2 * i] = (int16_t)((a[3 * i] | (uint16_t)a[3 * i + 1] << 8) & 0xFFF);
        r[2 * i + 1] = (int16_t)((a[3 * i + 1] >> 4 | (uint16_t)a[3 * i + 2] << 4) & 0xFFF);
    }
}

/* Compress_10 (round(x * 2^10 / q) mod 2^10) by a multiply and a shift, 5 bytes to 4 coefficients. */
static void compress10(uint8_t *r, const int16_t a[NN])
{
    for (int j = 0; j < NN / 4; ++j, r += 5) {
        uint16_t t[4];
        for (int k = 0; k < 4; ++k) {
            uint64_t d = (uint64_t)canon(a[4 * j + k]) << 10;
            d = ((d + 1665) * 1290167) >> 32;
            t[k] = (uint16_t)(d & 0x3FF);
        }
        r[0] = (uint8_t)t[0];
        r[1] = (uint8_t)(t[0] >> 8 | t[1] << 2);
        r[2] = (uint8_t)(t[1] >> 6 | t[2] << 4);
        r[3] = (uint8_t)(t[2] >> 4 | t[3] << 6);
        r[4] = (uint8_t)(t[3] >> 2);
    }
}

static void decompress10(int16_t r[NN], const uint8_t *a)
{
    for (int j = 0; j < NN / 4; ++j, a += 5) {
        uint16_t t[4] = {
            (uint16_t)(a[0] | (uint16_t)a[1] << 8),
            (uint16_t)(a[1] >> 2 | (uint16_t)a[2] << 6),
            (uint16_t)(a[2] >> 4 | (uint16_t)a[3] << 4),
            (uint16_t)(a[3] >> 6 | (uint16_t)a[4] << 2),
        };
        for (int k = 0; k < 4; ++k) r[4 * j + k] = (int16_t)(((uint32_t)(t[k] & 0x3FF) * Q + 512) >> 10);
    }
}

/* Compress_4: the product may pass 2^32, which only moves bits the mask drops. */
static void compress4(uint8_t *r, const int16_t a[NN])
{
    for (int i = 0; i < NN / 8; ++i, r += 4) {
        uint8_t t[8];
        for (int j = 0; j < 8; ++j) {
            uint32_t d = (uint32_t)canon(a[8 * i + j]) << 4;
            d = ((d + 1665) * 80635) >> 28;
            t[j] = (uint8_t)(d & 0xF);
        }
        r[0] = (uint8_t)(t[0] | t[1] << 4);
        r[1] = (uint8_t)(t[2] | t[3] << 4);
        r[2] = (uint8_t)(t[4] | t[5] << 4);
        r[3] = (uint8_t)(t[6] | t[7] << 4);
    }
}

static void decompress4(int16_t r[NN], const uint8_t *a)
{
    for (int i = 0; i < NN / 2; ++i) {
        r[2 * i] = (int16_t)(((uint32_t)(a[i] & 15) * Q + 8) >> 4);
        r[2 * i + 1] = (int16_t)(((uint32_t)(a[i] >> 4) * Q + 8) >> 4);
    }
}

/* Decompress_1 of the message: (q+1)/2 where its bit is set, chosen by a mask. */
static void frommsg(int16_t r[NN], const uint8_t m[32])
{
    for (int i = 0; i < 32; ++i)
        for (int j = 0; j < 8; ++j) {
            int16_t mask = (int16_t)-(int16_t)((m[i] >> j) & 1);
            r[8 * i + j] = (int16_t)(mask & ((Q + 1) / 2));
        }
}

/* Compress_1 back to the message's bits. */
static void tomsg(uint8_t m[32], const int16_t a[NN])
{
    for (int i = 0; i < 32; ++i) {
        uint8_t b = 0;
        for (int j = 0; j < 8; ++j) {
            uint32_t t = (uint32_t)canon(a[8 * i + j]) << 1;
            t = ((t + 1665) * 80635) >> 28;
            b |= (uint8_t)((t & 1) << j);
        }
        m[i] = b;
    }
}

/* SamplePolyCBD_2 of PRF_2(seed, nonce) = SHAKE256(seed || nonce, 128). */
static void noise(mlkem768_work_t *w, int16_t r[NN], const uint8_t seed[32], uint8_t nonce)
{
    k_hash(w->st, R_SHAKE256, 0x1F, seed, 32, &nonce, 1, w->buf, 128);
    for (int i = 0; i < NN / 8; ++i) {
        uint32_t t = (uint32_t)w->buf[4 * i] | (uint32_t)w->buf[4 * i + 1] << 8 | (uint32_t)w->buf[4 * i + 2] << 16 |
                     (uint32_t)w->buf[4 * i + 3] << 24;
        uint32_t d = (t & 0x55555555) + ((t >> 1) & 0x55555555);
        for (int j = 0; j < 8; ++j) {
            int16_t a = (int16_t)((d >> (4 * j)) & 3), b = (int16_t)((d >> (4 * j + 2)) & 3);
            r[8 * i + j] = (int16_t)(a - b);
        }
    }
}

/* A^[row][col] into w->a: SampleNTT(XOF(rho || col || row)), its coefficients below q (a block of
 * SHAKE128 is 168 bytes: 56 triples, none cut between blocks). From the public seed alone. */
static void matrix_entry(mlkem768_work_t *w, const uint8_t rho[32], int row, int col)
{
    uint8_t ext[2] = { (uint8_t)col, (uint8_t)row };
    unsigned pos = 0;
    memset(w->st, 0, sizeof w->st);
    k_absorb(w->st, R_SHAKE128, &pos, rho, 32);
    k_absorb(w->st, R_SHAKE128, &pos, ext, 2);
    k_finish(w->st, R_SHAKE128, pos, 0x1F);
    int n = 0;
    for (;;) {
        k_out(w->st, w->buf, R_SHAKE128);
        for (int p = 0; p < R_SHAKE128 && n < NN; p += 3) {
            uint16_t d1 = (uint16_t)((w->buf[p] | (uint16_t)w->buf[p + 1] << 8) & 0xFFF);
            uint16_t d2 = (uint16_t)((w->buf[p + 1] >> 4 | (uint16_t)w->buf[p + 2] << 4) & 0xFFF);
            if (d1 < Q) w->a[n++] = (int16_t)d1;
            if (d2 < Q && n < NN) w->a[n++] = (int16_t)d2;
        }
        if (n >= NN) return;
        keccakf(w->st);
    }
}

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

/* ------------------------------------------------------------------ K-PKE and ML-KEM */
void mlkem768_keypair(uint8_t ek[MLKEM768_EK], uint8_t dk[MLKEM768_DK], const uint8_t seed[MLKEM768_SEED], mlkem768_work_t *w)
{
    uint8_t k = KK;
    k_hash(w->st, R_SHA3_512, 0x06, seed, 32, &k, 1, w->kr, 64);   /* (rho, sigma) = G(d || k) */
    const uint8_t *rho = w->kr, *sigma = w->kr + 32;
    for (int i = 0; i < KK; ++i) {
        noise(w, w->s[i], sigma, (uint8_t)i);
        poly_ntt(w->s[i]);
    }
    for (int i = 0; i < KK; ++i) {   /* t^[i] = sum_j A^[i][j] o s^[j] + e^[i] */
        memset(w->acc, 0, sizeof w->acc);
        for (int j = 0; j < KK; ++j) {
            matrix_entry(w, rho, i, j);
            basemul_acc(w->acc, w->a, w->s[j]);
        }
        poly_reduce(w->acc);
        poly_tomont(w->acc);
        noise(w, w->e, sigma, (uint8_t)(KK + i));
        poly_ntt(w->e);
        poly_add(w->acc, w->e);
        poly_reduce(w->acc);
        poly_tobytes(ek + i * POLYBYTES, w->acc);
    }
    memcpy(ek + VECBYTES, rho, 32);
    for (int i = 0; i < KK; ++i) poly_tobytes(dk + i * POLYBYTES, w->s[i]);   /* dk = s^ || ek || H(ek) || z */
    memcpy(dk + VECBYTES, ek, MLKEM768_EK);
    k_hash(w->st, R_SHA3_256, 0x06, ek, MLKEM768_EK, NULL, 0, dk + VECBYTES + MLKEM768_EK, 32);
    memcpy(dk + VECBYTES + MLKEM768_EK + 32, seed + 32, 32);
    wipe(w, sizeof *w);
}

/* K-PKE.Encrypt(ek, m, coins) into ct (ek checked by the caller). */
static void pke_enc(uint8_t ct[MLKEM768_CT], const uint8_t ek[MLKEM768_EK], const uint8_t m[32], const uint8_t coins[32],
                    mlkem768_work_t *w)
{
    const uint8_t *rho = ek + VECBYTES;
    for (int i = 0; i < KK; ++i) {   /* r^ */
        noise(w, w->s[i], coins, (uint8_t)i);
        poly_ntt(w->s[i]);
    }
    for (int i = 0; i < KK; ++i) {   /* u[i] = NTT^-1(sum_j A^[j][i] o r^[j]) + e1[i] */
        memset(w->acc, 0, sizeof w->acc);
        for (int j = 0; j < KK; ++j) {
            matrix_entry(w, rho, j, i);
            basemul_acc(w->acc, w->a, w->s[j]);
        }
        poly_reduce(w->acc);
        poly_invntt(w->acc);
        noise(w, w->e, coins, (uint8_t)(KK + i));
        poly_add(w->acc, w->e);
        poly_reduce(w->acc);
        compress10(ct + i * 320, w->acc);
    }
    memset(w->acc, 0, sizeof w->acc);   /* v = NTT^-1(t^ o r^) + e2 + Decompress_1(m) */
    for (int j = 0; j < KK; ++j) {
        poly_frombytes(w->a, ek + j * POLYBYTES);
        basemul_acc(w->acc, w->a, w->s[j]);
    }
    poly_reduce(w->acc);
    poly_invntt(w->acc);
    noise(w, w->e, coins, (uint8_t)(2 * KK));
    poly_add(w->acc, w->e);
    frommsg(w->a, m);
    poly_add(w->acc, w->a);
    poly_reduce(w->acc);
    compress4(ct + CTU, w->acc);
}

/* K-PKE.Decrypt(dk_pke, ct): the message. */
static void pke_dec(uint8_t m[32], const uint8_t ct[MLKEM768_CT], const uint8_t *dkpke, mlkem768_work_t *w)
{
    memset(w->acc, 0, sizeof w->acc);   /* w = v - NTT^-1(s^ o NTT(u)) */
    for (int i = 0; i < KK; ++i) {
        decompress10(w->a, ct + i * 320);
        poly_ntt(w->a);
        poly_frombytes(w->e, dkpke + i * POLYBYTES);
        basemul_acc(w->acc, w->e, w->a);
    }
    poly_reduce(w->acc);
    poly_invntt(w->acc);
    decompress4(w->a, ct + CTU);
    for (int i = 0; i < NN; ++i) w->acc[i] = (int16_t)(w->a[i] - w->acc[i]);
    poly_reduce(w->acc);
    tomsg(m, w->acc);
}

/* FIPS 203's modulus check: every 12-bit coefficient of ek below q. */
static bool ek_ok(const uint8_t ek[MLKEM768_EK])
{
    for (int i = 0; i < VECBYTES / 3; ++i) {
        const uint8_t *a = ek + 3 * i;
        if ((a[0] | (a[1] & 0x0F) << 8) >= Q || (a[1] >> 4 | a[2] << 4) >= Q) return false;
    }
    return true;
}

bool mlkem768_encaps(uint8_t ct[MLKEM768_CT], uint8_t ss[MLKEM768_SS], const uint8_t ek[MLKEM768_EK], const uint8_t m[32],
                     mlkem768_work_t *w)
{
    if (!ek_ok(ek)) return false;
    uint8_t h[32];
    k_hash(w->st, R_SHA3_256, 0x06, ek, MLKEM768_EK, NULL, 0, h, 32);
    k_hash(w->st, R_SHA3_512, 0x06, m, 32, h, 32, w->kr, 64);   /* (K, r) = G(m || H(ek)) */
    pke_enc(ct, ek, m, w->kr + 32, w);
    memcpy(ss, w->kr, 32);
    wipe(w, sizeof *w);
    return true;
}

bool mlkem768_decaps(uint8_t ss[MLKEM768_SS], const uint8_t ct[MLKEM768_CT], const uint8_t dk[MLKEM768_DK], mlkem768_work_t *w)
{
    const uint8_t *ek = dk + VECBYTES, *h = ek + MLKEM768_EK, *z = h + 32;
    uint8_t hh[32], m[32], kbar[32];
    k_hash(w->st, R_SHA3_256, 0x06, ek, MLKEM768_EK, NULL, 0, hh, 32);
    if (memcmp(hh, h, 32) != 0) return false;                   /* (H(ek) is public: no secret in the compare) */
    pke_dec(m, ct, dk, w);
    k_hash(w->st, R_SHA3_512, 0x06, m, 32, h, 32, w->kr, 64);   /* (K', r') = G(m' || h) */
    pke_enc(w->ct, ek, m, w->kr + 32, w);
    k_hash(w->st, R_SHAKE256, 0x1F, z, 32, ct, MLKEM768_CT, kbar, 32);   /* K_bar = J(z || c) */
    uint32_t diff = 0;
    for (int i = 0; i < MLKEM768_CT; ++i) diff |= (uint32_t)(w->ct[i] ^ ct[i]);
    uint8_t take = (uint8_t)(0u - ((diff | (0u - diff)) >> 31));   /* 0xFF when c' != c: K_bar */
    for (int i = 0; i < 32; ++i) ss[i] = (uint8_t)(w->kr[i] ^ (take & (w->kr[i] ^ kbar[i])));
    wipe(m, sizeof m);
    wipe(kbar, sizeof kbar);
    wipe(w, sizeof *w);
    return true;
}

/* ------------------------------------------------------------------ a fixed vector */
#include "mlkem768_kat.h"

int mlkem768_selftest(mlkem768_work_t *w, uint8_t scratch[MLKEM768_SELFTEST_SCRATCH])
{
    uint8_t *ek = scratch, *dk = scratch + MLKEM768_EK, *ct = dk + MLKEM768_DK;   /* (the caller's: 4.6 KB, never kept) */
    uint8_t seed[64], m[32], ss[32], ss2[32], h[32];
    int bad = 0;
    for (int i = 0; i < 64; ++i) seed[i] = (uint8_t)i;
    for (int i = 0; i < 32; ++i) m[i] = (uint8_t)(64 + i);
    mlkem768_keypair(ek, dk, seed, w);
    mlkem_sha3_256(h, ek, MLKEM768_EK);
    bad += memcmp(h, KAT_EK_SHA3, 32) != 0;
    mlkem_sha3_256(h, dk, MLKEM768_DK);
    bad += memcmp(h, KAT_DK_SHA3, 32) != 0;
    bad += !mlkem768_encaps(ct, ss, ek, m, w);
    mlkem_sha3_256(h, ct, MLKEM768_CT);
    bad += memcmp(h, KAT_CT_SHA3, 32) != 0;
    bad += memcmp(ss, KAT_SS, 32) != 0;
    bad += !mlkem768_decaps(ss2, ct, dk, w) || memcmp(ss2, KAT_SS, 32) != 0;
    ct[0] ^= 1;   /* a ciphertext that does not check: its own secret, J(z || c) */
    bad += !mlkem768_decaps(ss2, ct, dk, w) || memcmp(ss2, KAT_SS_BAD, 32) != 0;
    wipe(scratch, MLKEM768_SELFTEST_SCRATCH);
    return bad;
}
