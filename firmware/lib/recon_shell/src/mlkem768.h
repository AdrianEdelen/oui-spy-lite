/**
 * mlkem768.h - ML-KEM-768 (FIPS 203), the post-quantum key encapsulation CHAT's keys of a
 * conversation's own stand on beside X25519, with SHA3 and SHAKE (FIPS 202) under it.
 *
 * Plain C99, nothing but <stdint.h>, <stddef.h> and <string.h>: the boards and the host run the
 * same code. No branch, table index or division depends on a secret (the coefficients' rounding
 * is a multiply and a shift, as the reference implementation has done since KyberSlash), and a
 * ciphertext's check in decapsulation is compared whole, then selected by a mask.
 *
 * Its working memory is the caller's (mlkem768_work_t, about 5 KB: a board's loop task has 8 KB
 * of stack, so it goes on the heap) and the stack takes a few hundred bytes. The matrix A is made
 * one entry at a time from its seed as it is needed, never kept whole.
 *
 * The host test checks every function against OpenSSL's own ML-KEM-768 (and SHA3 and SHAKE)
 * on thousands of random seeds, messages and broken ciphertexts (test/host/mlkem_test.cpp);
 * mlkem768_selftest() runs a fixed vector from it on a board (`chat selftest`).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MLKEM768_EK 1184   /* encapsulation (public) key */
#define MLKEM768_DK 2400   /* decapsulation (private) key, as FIPS 203 lays it out */
#define MLKEM768_CT 1088   /* ciphertext */
#define MLKEM768_SS 32     /* shared secret */
#define MLKEM768_SEED 64   /* d || z: the private key, all of it, in 64 bytes */

typedef struct {
    int16_t s[3][256];          /* a vector: the secret, or r (in the NTT's domain) */
    int16_t acc[256], a[256], e[256];
    uint64_t st[25];            /* Keccak's state */
    uint8_t buf[168];           /* a block squeezed (SHAKE128's rate), or a PRF's 128 bytes */
    uint8_t ct[MLKEM768_CT];    /* decapsulation's ciphertext made again */
    uint8_t kr[64];
} mlkem768_work_t;

/* The key pair of seed (d || z: FIPS 203's KeyGen_internal): what the seed makes, always the same. */
void mlkem768_keypair(uint8_t ek[MLKEM768_EK], uint8_t dk[MLKEM768_DK], const uint8_t seed[MLKEM768_SEED], mlkem768_work_t *w);

/* A shared secret and its ciphertext for ek, from m (32 random bytes: Encaps_internal); false when
 * ek is not a key (a coefficient not below q: FIPS 203's modulus check), ct and ss then not set. */
bool mlkem768_encaps(uint8_t ct[MLKEM768_CT], uint8_t ss[MLKEM768_SS], const uint8_t ek[MLKEM768_EK], const uint8_t m[32],
                     mlkem768_work_t *w);

/* The shared secret of ct under dk (Decaps_internal: a ciphertext that does not check gives a
 * secret of its own, J(z || ct), never a hint which); false when dk's hash of its public key is
 * not that key's (FIPS 203's hash check), ss then not set. */
bool mlkem768_decaps(uint8_t ss[MLKEM768_SS], const uint8_t ct[MLKEM768_CT], const uint8_t dk[MLKEM768_DK], mlkem768_work_t *w);

/* FIPS 202, for the tests and for whoever needs one. */
void mlkem_sha3_256(uint8_t out[32], const uint8_t *in, size_t n);
void mlkem_sha3_512(uint8_t out[64], const uint8_t *in, size_t n);
void mlkem_shake128(uint8_t *out, size_t outLen, const uint8_t *in, size_t n);
void mlkem_shake256(uint8_t *out, size_t outLen, const uint8_t *in, size_t n);

/* A fixed vector (made by OpenSSL, the host test checks it is still OpenSSL's): keys, a
 * ciphertext, a secret, and a broken ciphertext's own secret; 0 when all match. scratch: the
 * caller's, for the keys and the ciphertext (wiped after). */
#define MLKEM768_SELFTEST_SCRATCH (MLKEM768_EK + MLKEM768_DK + MLKEM768_CT)
int mlkem768_selftest(mlkem768_work_t *w, uint8_t scratch[MLKEM768_SELFTEST_SCRATCH]);

#ifdef __cplusplus
}
#endif
