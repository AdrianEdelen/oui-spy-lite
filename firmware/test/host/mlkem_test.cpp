// mlkem_test - the boards' ML-KEM-768 (lib/recon_shell/src/mlkem768.c) against OpenSSL's own
// (3.5 and later carry FIPS 203): SHA3-256, SHA3-512, SHAKE128 and SHAKE256 for every length
// around their block edges; the NTT's table made again from its formula, the NTT against
// schoolbook multiplication in Z_q[X]/(X^256 + 1); every compression against exact rounding, for
// every value; then the KEM: keys from 64-byte seeds byte for byte as OpenSSL makes them,
// encapsulation with a set message (OpenSSL's "ikme") byte for byte, each decapsulating the
// other's, broken ciphertexts giving OpenSSL's own rejection secret, keys that fail FIPS 203's
// modulus and hash checks refused. The fixed vector a board checks (`chat selftest`,
// mlkem768_kat.h) is OpenSSL's: `mlkem_test --kat` writes it.
//
// The .c is included whole: its static parts (the table, the NTT, the compressions) are tested too.
#include "../../lib/recon_shell/src/mlkem768.c"

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/params.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

static long checks = 0, fails = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        ++checks;                                                           \
        if (!(c)) {                                                         \
            if (++fails <= 40) {                                            \
                printf("FAIL %s:%d: ", __FILE__, __LINE__);                 \
                printf(__VA_ARGS__);                                        \
                printf("\n");                                               \
            }                                                               \
        }                                                                   \
    } while (0)

static std::mt19937_64 rng(20261204);
static void fill(uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)rng();
}

// ---------------------------------------------------------------- OpenSSL's
static void ossl_digest(const char *name, const uint8_t *in, size_t n, uint8_t *out, size_t outLen)
{
    EVP_MD *md = EVP_MD_fetch(NULL, name, NULL);
    EVP_MD_CTX *c = EVP_MD_CTX_new();
    EVP_DigestInit_ex(c, md, NULL);
    EVP_DigestUpdate(c, in, n);
    if (EVP_MD_get_flags(md) & EVP_MD_FLAG_XOF) EVP_DigestFinalXOF(c, out, outLen);
    else EVP_DigestFinal_ex(c, out, NULL);
    EVP_MD_CTX_free(c);
    EVP_MD_free(md);
}

static EVP_PKEY *ossl_keygen(const uint8_t seed[64])
{
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_name(NULL, "ML-KEM-768", NULL);
    EVP_PKEY *k = NULL;
    OSSL_PARAM p[2] = { OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_ML_KEM_SEED, (void *)seed, 64), OSSL_PARAM_construct_end() };
    if (!c || EVP_PKEY_keygen_init(c) != 1 || EVP_PKEY_CTX_set_params(c, p) != 1 || EVP_PKEY_keygen(c, &k) != 1) k = NULL;
    EVP_PKEY_CTX_free(c);
    return k;
}

static bool ossl_raw(EVP_PKEY *k, bool priv, uint8_t *out, size_t want)
{
    size_t n = want;
    int r = priv ? EVP_PKEY_get_raw_private_key(k, out, &n) : EVP_PKEY_get_raw_public_key(k, out, &n);
    return r == 1 && n == want;
}

static bool ossl_encaps(const uint8_t ek[MLKEM768_EK], const uint8_t m[32], uint8_t ct[MLKEM768_CT], uint8_t ss[32])
{
    EVP_PKEY *k = EVP_PKEY_new_raw_public_key_ex(NULL, "ML-KEM-768", NULL, ek, MLKEM768_EK);
    if (!k) return false;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_pkey(NULL, k, NULL);
    OSSL_PARAM p[2] = { OSSL_PARAM_construct_octet_string(OSSL_KEM_PARAM_IKME, (void *)m, 32), OSSL_PARAM_construct_end() };
    size_t cl = MLKEM768_CT, sl = 32;
    bool ok = c && EVP_PKEY_encapsulate_init(c, p) == 1 && EVP_PKEY_encapsulate(c, ct, &cl, ss, &sl) == 1 && cl == MLKEM768_CT && sl == 32;
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(k);
    return ok;
}

static bool ossl_decaps(const uint8_t dk[MLKEM768_DK], const uint8_t ct[MLKEM768_CT], uint8_t ss[32])
{
    EVP_PKEY *k = EVP_PKEY_new_raw_private_key_ex(NULL, "ML-KEM-768", NULL, dk, MLKEM768_DK);
    if (!k) return false;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_pkey(NULL, k, NULL);
    size_t sl = 32;
    bool ok = c && EVP_PKEY_decapsulate_init(c, NULL) == 1 && EVP_PKEY_decapsulate(c, ss, &sl, ct, MLKEM768_CT) == 1 && sl == 32;
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(k);
    return ok;
}


// the vector a board checks: OpenSSL's keys for seed 0..63, its ciphertext for message 64..95
struct Kat {
    uint8_t ek[32], dk[32], ct[32], ss[32], bad[32];
};
static bool ossl_kat(Kat &k)
{
    uint8_t seed[64], m[32], ek[MLKEM768_EK], dk[MLKEM768_DK], ct[MLKEM768_CT];
    for (int i = 0; i < 64; ++i) seed[i] = (uint8_t)i;
    for (int i = 0; i < 32; ++i) m[i] = (uint8_t)(64 + i);
    EVP_PKEY *p = ossl_keygen(seed);
    bool ok = p && ossl_raw(p, false, ek, sizeof ek) && ossl_raw(p, true, dk, sizeof dk) && ossl_encaps(ek, m, ct, k.ss);
    EVP_PKEY_free(p);
    if (!ok) return false;
    ossl_digest("SHA3-256", ek, sizeof ek, k.ek, 32);
    ossl_digest("SHA3-256", dk, sizeof dk, k.dk, 32);
    ossl_digest("SHA3-256", ct, sizeof ct, k.ct, 32);
    ct[0] ^= 1;
    return ossl_decaps(dk, ct, k.bad);
}

static void print_arr(FILE *f, const char *name, const uint8_t *p)
{
    fprintf(f, "static const uint8_t %s[32] = {", name);
    for (int i = 0; i < 32; ++i) fprintf(f, "%s0x%02x", i ? ", " : " ", p[i]);
    fprintf(f, " };\n");
}

// ---------------------------------------------------------------- the ring, by the book
static int md(long x) { return (int)(((x % Q) + Q) % Q); }

static void schoolbook(int r[NN], const int a[NN], const int b[NN])
{
    long t[NN] = { 0 };
    for (int i = 0; i < NN; ++i)
        for (int j = 0; j < NN; ++j) {
            long p = (long)a[i] * b[j];
            if (i + j < NN) t[i + j] += p;
            else t[i + j - NN] -= p;   // X^256 = -1
        }
    for (int i = 0; i < NN; ++i) r[i] = md(t[i]);
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--kat") == 0) {
        Kat k;
        if (!ossl_kat(k)) {
            fprintf(stderr, "OpenSSL has no ML-KEM-768 here (3.5 or later needed)\n");
            return 1;
        }
        FILE *f = stdout;
        fprintf(f, "/* mlkem768_kat.h - ML-KEM-768 as OpenSSL makes it (test/host/mlkem_test.cpp --kat wrote this):\n"
                   " * the keys of seed 0, 1, .. 63 and the ciphertext of message 64, 65, .. 95 (SHA3-256 of each), the\n"
                   " * shared secret, and the secret of that ciphertext with its first bit flipped (FIPS 203's implicit\n"
                   " * rejection). mlkem768_selftest() checks a board's own against them. */\n#pragma once\n\n");
        print_arr(f, "KAT_EK_SHA3", k.ek);
        print_arr(f, "KAT_DK_SHA3", k.dk);
        print_arr(f, "KAT_CT_SHA3", k.ct);
        print_arr(f, "KAT_SS", k.ss);
        print_arr(f, "KAT_SS_BAD", k.bad);
        return 0;
    }

    // ---- FIPS 202 against OpenSSL, every length 0..700 (the block edges: 72, 136, 168 and their multiples)
    for (size_t n = 0; n <= 700; ++n) {
        std::vector<uint8_t> in(n + 1);
        fill(in.data(), n);
        uint8_t a[64], b[64];
        mlkem_sha3_256(a, in.data(), n);
        ossl_digest("SHA3-256", in.data(), n, b, 32);
        CHECK(!memcmp(a, b, 32), "SHA3-256 of %zu bytes", n);
        mlkem_sha3_512(a, in.data(), n);
        ossl_digest("SHA3-512", in.data(), n, b, 64);
        CHECK(!memcmp(a, b, 64), "SHA3-512 of %zu bytes", n);
        size_t ol = 1 + n % 600;   // outputs of every length too, across several blocks
        std::vector<uint8_t> x(ol), y(ol);
        mlkem_shake128(x.data(), ol, in.data(), n);
        ossl_digest("SHAKE128", in.data(), n, y.data(), ol);
        CHECK(x == y, "SHAKE128 of %zu bytes, %zu out", n, ol);
        mlkem_shake256(x.data(), ol, in.data(), n);
        ossl_digest("SHAKE256", in.data(), n, y.data(), ol);
        CHECK(x == y, "SHAKE256 of %zu bytes, %zu out", n, ol);
    }

    // ---- the NTT's table from its formula: 17^brv7(i) * 2^16 mod q, centred
    for (int i = 0; i < 128; ++i) {
        int br = 0;
        for (int b = 0; b < 7; ++b) br |= ((i >> b) & 1) << (6 - b);
        long v = 1;
        for (int e = 0; e < br; ++e) v = v * 17 % Q;
        v = v * 65536 % Q;
        if (v > Q / 2) v -= Q;
        CHECK(ZETAS[i] == v, "zeta %d: %d, not %ld", i, ZETAS[i], v);
    }

    // ---- multiplication through the NTT (as keygen does: ntt, basemul, tomont / invntt) against the book
    for (int t = 0; t < 200; ++t) {
        int16_t a[NN], b[NN], acc[NN] = { 0 };
        int ai[NN], bi[NN], want[NN];
        for (int i = 0; i < NN; ++i) {
            ai[i] = (int)(rng() % Q);
            bi[i] = t % 2 ? (int)(rng() % 5) - 2 : (int)(rng() % Q);   // a noise-sized one, and a full one
            a[i] = (int16_t)ai[i];
            b[i] = (int16_t)(bi[i] > Q / 2 ? bi[i] - Q : bi[i]);
        }
        schoolbook(want, ai, bi);
        poly_ntt(a);
        poly_ntt(b);
        basemul_acc(acc, a, b);
        poly_reduce(acc);
        poly_invntt(acc);
        bool same = true;
        for (int i = 0; i < NN; ++i) same &= md(acc[i]) == want[i];
        CHECK(same, "a * b through the NTT, try %d", t);
    }

    // ---- every compression against exact rounding, every value of every coefficient's range
    {
        bool c10 = true, c4 = true, c1 = true, d10 = true, d4 = true, canonOk = true;
        for (int x = -(Q - 1); x <= Q - 1; ++x) {
            int v = md(x);
            canonOk &= canon((int16_t)x) == v;
            int16_t p[NN];
            for (int i = 0; i < NN; ++i) p[i] = (int16_t)x;
            uint8_t r10[320], r4[128], m[32];
            compress10(r10, p);
            compress4(r4, p);
            tomsg(m, p);
            int e10 = (int)(((long)v * 1024 * 2 + Q) / (2 * Q)) & 1023;   // round(v * 2^d / q) mod 2^d
            int e4 = (int)(((long)v * 16 * 2 + Q) / (2 * Q)) & 15;
            int e1 = (int)(((long)v * 2 * 2 + Q) / (2 * Q)) & 1;
            c10 &= (r10[0] | (r10[1] & 3) << 8) == e10;
            c4 &= (r4[0] & 15) == e4;
            c1 &= (m[0] & 1) == e1;
        }
        for (int y = 0; y < 1024; ++y) {   // round(y * q / 2^10)
            uint8_t r[320] = { 0 };
            r[0] = (uint8_t)y;
            r[1] = (uint8_t)(y >> 8);
            int16_t p[NN];
            decompress10(p, r);
            d10 &= p[0] == (int)(((long)y * Q * 2 + 1024) / 2048);
        }
        for (int y = 0; y < 16; ++y) {
            uint8_t r[128] = { 0 };
            r[0] = (uint8_t)y;
            int16_t p[NN];
            decompress4(p, r);
            d4 &= p[0] == (int)(((long)y * Q * 2 + 16) / 32);
        }
        CHECK(canonOk, "canon");
        CHECK(c10 && c4 && c1, "compress: 10 %d, 4 %d, 1 %d", c10, c4, c1);
        CHECK(d10 && d4, "decompress: 10 %d, 4 %d", d10, d4);
    }

    // ---- the KEM against OpenSSL
    static mlkem768_work_t w;
    int keys = 0, broken = 0;
    double tKey = 0, tEnc = 0, tDec = 0;
    auto now = [] { return std::chrono::steady_clock::now(); };
    auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    for (int t = 0; t < 1500; ++t) {
        uint8_t seed[64], m[32], ek[MLKEM768_EK], dk[MLKEM768_DK], oek[MLKEM768_EK], odk[MLKEM768_DK];
        uint8_t ct[MLKEM768_CT], oct[MLKEM768_CT], ss[32], oss[32], s2[32], s3[32];
        fill(seed, 64);
        fill(m, 32);
        auto t0 = now();
        mlkem768_keypair(ek, dk, seed, &w);
        auto t1 = now();
        EVP_PKEY *p = ossl_keygen(seed);
        CHECK(p && ossl_raw(p, false, oek, sizeof oek) && ossl_raw(p, true, odk, sizeof odk), "OpenSSL keygen");
        EVP_PKEY_free(p);
        CHECK(!memcmp(ek, oek, sizeof ek), "ek of seed %d", t);
        CHECK(!memcmp(dk, odk, sizeof dk), "dk of seed %d", t);
        auto t2 = now();
        CHECK(mlkem768_encaps(ct, ss, ek, m, &w), "encaps refused a good key");
        auto t3 = now();
        CHECK(ossl_encaps(ek, m, oct, oss), "OpenSSL encaps");
        CHECK(!memcmp(ct, oct, sizeof ct), "ct %d", t);
        CHECK(!memcmp(ss, oss, 32), "ss %d", t);
        auto t4 = now();
        CHECK(mlkem768_decaps(s2, oct, dk, &w) && !memcmp(s2, oss, 32), "decaps of OpenSSL's ct %d", t);
        auto t5 = now();
        CHECK(ossl_decaps(odk, ct, s3) && !memcmp(s3, ss, 32), "OpenSSL decaps of ours %d", t);
        tKey += ms(t0, t1);
        tEnc += ms(t2, t3);
        tDec += ms(t4, t5);
        keys++;
        // broken ciphertexts: a bit anywhere, a byte, the last byte; both give the same rejection secret
        for (int b = 0; b < 3; ++b) {
            uint8_t bad[MLKEM768_CT];
            memcpy(bad, ct, sizeof bad);
            size_t at = b == 2 ? MLKEM768_CT - 1 : rng() % MLKEM768_CT;
            bad[at] ^= b == 1 ? (uint8_t)(1 + rng() % 255) : (uint8_t)(1 << (rng() % 8));
            uint8_t a1[32], a2[32];
            CHECK(mlkem768_decaps(a1, bad, dk, &w), "decaps refused a broken ct");
            CHECK(ossl_decaps(odk, bad, a2), "OpenSSL decaps of a broken ct");
            CHECK(!memcmp(a1, a2, 32), "rejection secret, ct broken at %zu", at);
            CHECK(memcmp(a1, ss, 32) != 0, "a broken ct gave the real secret");
            broken++;
        }
    }

    // ---- FIPS 203's checks: a coefficient at or past q in ek, refused (as OpenSSL refuses it); a dk whose
    // hash of its ek is wrong, refused
    {
        uint8_t seed[64], ek[MLKEM768_EK], dk[MLKEM768_DK], ct[MLKEM768_CT], ss[32], m[32];
        fill(seed, 64);
        fill(m, 32);
        mlkem768_keypair(ek, dk, seed, &w);
        for (int t = 0; t < 50; ++t) {
            uint8_t bad[MLKEM768_EK];
            memcpy(bad, ek, sizeof bad);
            int c = (int)(rng() % (VECBYTES / 3)), hi = (int)(rng() % 2);
            int v = Q + (int)(rng() % (4096 - Q));
            uint8_t *a = bad + 3 * c;
            if (!hi) {
                a[0] = (uint8_t)v;
                a[1] = (uint8_t)((a[1] & 0xF0) | (v >> 8));
            } else {
                a[1] = (uint8_t)((a[1] & 0x0F) | (v & 15) << 4);
                a[2] = (uint8_t)(v >> 4);
            }
            CHECK(!mlkem768_encaps(ct, ss, bad, m, &w), "encaps took a coefficient %d (place %d)", v, 2 * c + hi);
            uint8_t oct[MLKEM768_CT], oss[32];
            CHECK(!ossl_encaps(bad, m, oct, oss), "OpenSSL took a coefficient %d", v);
        }
        uint8_t q1[MLKEM768_EK];   // exactly q-1 everywhere it is set: taken
        memcpy(q1, ek, sizeof q1);
        q1[0] = (uint8_t)((Q - 1) & 0xFF);
        q1[1] = (uint8_t)((q1[1] & 0xF0) | ((Q - 1) >> 8));
        CHECK(mlkem768_encaps(ct, ss, q1, m, &w), "encaps refused q-1");
        uint8_t badDk[MLKEM768_DK];
        memcpy(badDk, dk, sizeof badDk);
        badDk[VECBYTES + MLKEM768_EK] ^= 1;   // H(ek)
        CHECK(mlkem768_encaps(ct, ss, ek, m, &w), "encaps");
        uint8_t s2[32];
        memset(s2, 0xA5, 32);
        CHECK(!mlkem768_decaps(s2, ct, badDk, &w), "decaps took a dk whose H(ek) is not its ek's");
        bool untouched = true;
        for (int i = 0; i < 32; ++i) untouched &= s2[i] == 0xA5;
        CHECK(untouched, "a refused decaps wrote the secret");
        badDk[VECBYTES + MLKEM768_EK] ^= 1;
        badDk[VECBYTES + 5] ^= 1;   // ek inside dk changed, its hash not
        CHECK(!mlkem768_decaps(s2, ct, badDk, &w), "decaps took a dk whose ek changed");
    }

    // ---- the work area is wiped after each call (no secret left in it)
    {
        uint8_t seed[64], ek[MLKEM768_EK], dk[MLKEM768_DK], ct[MLKEM768_CT], ss[32], m[32];
        fill(seed, 64);
        fill(m, 32);
        mlkem768_keypair(ek, dk, seed, &w);
        bool z = true;
        for (size_t i = 0; i < sizeof w; ++i) z &= ((uint8_t *)&w)[i] == 0;
        CHECK(z, "work left after keypair");
        mlkem768_encaps(ct, ss, ek, m, &w);
        z = true;
        for (size_t i = 0; i < sizeof w; ++i) z &= ((uint8_t *)&w)[i] == 0;
        CHECK(z, "work left after encaps");
        mlkem768_decaps(ss, ct, dk, &w);
        z = true;
        for (size_t i = 0; i < sizeof w; ++i) z &= ((uint8_t *)&w)[i] == 0;
        CHECK(z, "work left after decaps");
    }

    // ---- the board's fixed vector: OpenSSL's still, and the code meets it
    {
        Kat k;
        CHECK(ossl_kat(k), "OpenSSL's vector");
        CHECK(!memcmp(k.ek, KAT_EK_SHA3, 32) && !memcmp(k.dk, KAT_DK_SHA3, 32) && !memcmp(k.ct, KAT_CT_SHA3, 32) &&
                  !memcmp(k.ss, KAT_SS, 32) && !memcmp(k.bad, KAT_SS_BAD, 32),
              "mlkem768_kat.h is not OpenSSL's: run mlkem_test --kat > lib/recon_shell/src/mlkem768_kat.h");
        static uint8_t scratch[MLKEM768_SELFTEST_SCRATCH];
        int st = mlkem768_selftest(&w, scratch);
        CHECK(st == 0, "mlkem768_selftest: %d failed", st);
        bool clean = true;
        for (uint8_t x : scratch) clean = clean && x == 0;
        CHECK(clean, "mlkem768_selftest: its scratch not wiped");
    }

    printf("%ld checks, %ld failed: %d key pairs, ciphertexts and secrets as OpenSSL's, %d broken ciphertexts "
           "(host: keygen %.3f ms, encaps %.3f ms, decaps %.3f ms), work area %zu bytes\n",
           checks, fails, keys, broken, tKey / keys, tEnc / keys, tDec / keys, sizeof(mlkem768_work_t));
    return fails ? 1 : 0;
}
