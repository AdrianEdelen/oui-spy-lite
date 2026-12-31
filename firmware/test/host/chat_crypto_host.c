/* chat_crypto_host.c - CHAT's primitives on the host, over OpenSSL 3, for the host tests
 * (chat_crypto.h). The boards' own (mbedtls) meet the same published vectors in `chat selftest`. */
#include "chat_crypto.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <string.h>

void chat_random(uint8_t *out, size_t n) { RAND_bytes(out, (int)n); }

static bool mul(uint8_t r[32], const uint8_t k[32], const uint8_t *u)
{
    EVP_PKEY *priv = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, k, 32);
    if (!priv) return false;
    bool ok = false;
    if (!u) {
        size_t len = 32;
        ok = EVP_PKEY_get_raw_public_key(priv, r, &len) == 1 && len == 32;
    } else {
        EVP_PKEY *pub = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, u, 32);
        EVP_PKEY_CTX *c = pub ? EVP_PKEY_CTX_new(priv, NULL) : NULL;
        size_t len = 32;
        ok = c && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, pub) == 1 && EVP_PKEY_derive(c, r, &len) == 1 && len == 32;
        EVP_PKEY_CTX_free(c);
        EVP_PKEY_free(pub);
    }
    EVP_PKEY_free(priv);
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

int g_chat_x25519_calls;   /* (chat_svc_test counts them: what a board's loop would spend) */

bool chat_x25519(uint8_t out[32], const uint8_t sk[32], const uint8_t pk[32])
{
    g_chat_x25519_calls++;
    if (!mul(out, sk, pk)) return false;
    uint8_t z = 0;
    for (int i = 0; i < 32; ++i) z |= out[i];
    return z != 0;
}

void chat_hmac_sha256(uint8_t out[32], const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen)
{
    unsigned int len = 32;
    HMAC(EVP_sha256(), key, (int)keyLen, msg, msgLen, out, &len);
}

void chat_sha256(uint8_t out[32], const uint8_t *msg, size_t n) { SHA256(msg, n, out); }

static bool gcm(bool enc, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *in, size_t n,
                uint8_t *out, uint8_t *tag, size_t tagLen)
{
    if (tagLen < 12 || tagLen > 16) return false;
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    int len = 0;
    bool ok = c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, NULL, NULL, enc) == 1 &&
              EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) == 1 && EVP_CipherInit_ex(c, NULL, NULL, key, nonce, enc) == 1 &&
              (!aadLen || EVP_CipherUpdate(c, NULL, &len, aad, (int)aadLen) == 1) && EVP_CipherUpdate(c, out, &len, in, (int)n) == 1;
    if (ok && !enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, (int)tagLen, tag) == 1;
    if (ok) ok = EVP_CipherFinal_ex(c, out + len, &len) == 1;
    if (ok && enc) ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, (int)tagLen, tag) == 1;
    EVP_CIPHER_CTX_free(c);
    return ok;
}

bool chat_gcm_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *pt, size_t n,
                   uint8_t *ct, uint8_t *tag, size_t tagLen)
{
    return gcm(true, key, nonce, aad, aadLen, pt, n, ct, tag, tagLen);
}

bool chat_gcm_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *ct, size_t n,
                   const uint8_t *tag, size_t tagLen, uint8_t *pt)
{
    return gcm(false, key, nonce, aad, aadLen, ct, n, pt, (uint8_t *)tag, tagLen);
}
