/* chat_crypto.c - CHAT's primitives on the boards, over mbedtls 2.28 (chat_crypto.h). */
#include "chat_crypto.h"

#include <esp_random.h>
#include <mbedtls/ecp.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/sha256.h>
#include <string.h>

void chat_random(uint8_t *out, size_t n) { esp_fill_random(out, n); }

/* mbedtls's ecp_mul wants an RNG for blinding (Montgomery curves use it to randomise the ladder). */
static int rng(void *ctx, unsigned char *out, size_t n)
{
    (void)ctx;
    esp_fill_random(out, n);
    return 0;
}

/* r = k * u on Curve25519, all little-endian 32 bytes as RFC 7748 writes them. */
static bool mul(uint8_t r[32], const uint8_t k[32], const uint8_t *u)
{
    uint8_t kk[32];
    memcpy(kk, k, 32);
    kk[0] &= 248;   /* clamped (mbedtls checks a private key is) */
    kk[31] &= 127;
    kk[31] |= 64;
    mbedtls_ecp_group grp;
    mbedtls_mpi d;
    mbedtls_ecp_point P, R;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&d);
    mbedtls_ecp_point_init(&P);
    mbedtls_ecp_point_init(&R);
    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) == 0 && mbedtls_mpi_read_binary_le(&d, kk, 32) == 0;
    if (ok && u) {
        uint8_t uu[32];
        memcpy(uu, u, 32);
        uu[31] &= 127;   /* RFC 7748: the top bit of u is ignored */
        ok = mbedtls_ecp_point_read_binary(&grp, &P, uu, 32) == 0;
    }
    if (ok) ok = mbedtls_ecp_mul(&grp, &R, &d, u ? &P : &grp.G, rng, NULL) == 0;
    if (ok) ok = mbedtls_mpi_write_binary_le(&R.X, r, 32) == 0;
    mbedtls_ecp_point_free(&R);
    mbedtls_ecp_point_free(&P);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_group_free(&grp);
    memset(kk, 0, sizeof kk);
    return ok;
}

bool chat_x25519_keygen(uint8_t sk[32], uint8_t pk[32])
{
    chat_random(sk, 32);
    sk[0] &= 248;
    sk[31] &= 127;
    sk[31] |= 64;
    return mul(pk, sk, NULL);
}

bool chat_x25519_pub(uint8_t pk[32], const uint8_t sk[32]) { return mul(pk, sk, NULL); }

bool chat_x25519(uint8_t out[32], const uint8_t sk[32], const uint8_t pk[32])
{
    if (!mul(out, sk, pk)) return false;
    uint8_t z = 0;
    for (int i = 0; i < 32; ++i) z |= out[i];
    return z != 0;   /* a low-order point gives all zeros: not a key */
}

void chat_hmac_sha256(uint8_t out[32], const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen)
{
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, keyLen, msg, msgLen, out);
}

void chat_sha256(uint8_t out[32], const uint8_t *msg, size_t n) { mbedtls_sha256(msg, n, out, 0); }

bool chat_gcm_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *pt, size_t n,
                   uint8_t *ct, uint8_t *tag, size_t tagLen)
{
    if (tagLen < 12 || tagLen > 16) return false;
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
              mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, nonce, 12, aad, aadLen, pt, ct, tagLen, tag) == 0;
    mbedtls_gcm_free(&g);
    return ok;
}

bool chat_gcm_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *ct, size_t n,
                   const uint8_t *tag, size_t tagLen, uint8_t *pt)
{
    if (tagLen < 12 || tagLen > 16) return false;
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    bool ok = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256) == 0 &&
              mbedtls_gcm_auth_decrypt(&g, n, nonce, 12, aad, aadLen, tag, tagLen, ct, pt) == 0;
    mbedtls_gcm_free(&g);
    return ok;
}
