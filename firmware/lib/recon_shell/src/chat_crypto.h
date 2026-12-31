/**
 * chat_crypto.h - the few primitives CHAT's keys of a conversation's own stand on: X25519 (RFC
 * 7748), HMAC-SHA256 and AES-256-GCM, with randomness. On the boards mbedtls carries them
 * (chat_crypto.c: X25519 in software, AES in hardware); the host tests the same protocol over
 * OpenSSL (test/host/chat_crypto_host.c). Everything built on them (HKDF, the keys, sealing a
 * frame) is chat_core.c's, plain C, tested on the host; `chat selftest` runs the published vectors
 * against the board's own (chat_crypto_selftest).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* n random bytes (the hardware generator on a board). */
void chat_random(uint8_t *out, size_t n);

/* A private key from 32 random bytes, clamped as RFC 7748 says, and its public key; false when the
 * public key could not be made (then neither is to be used). */
bool chat_x25519_keygen(uint8_t sk[32], uint8_t pk[32]);
/* out = X25519(sk, pk): the shared secret; false when pk is not a key (an all-zero result). */
bool chat_x25519(uint8_t out[32], const uint8_t sk[32], const uint8_t pk[32]);
/* The public key of sk. */
bool chat_x25519_pub(uint8_t pk[32], const uint8_t sk[32]);

void chat_hmac_sha256(uint8_t out[32], const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen);
void chat_sha256(uint8_t out[32], const uint8_t *msg, size_t n);

/* AES-256-GCM: ct (n bytes) and its tag of tagLen bytes (12 to 16: a shorter one is the full tag's
 * first bytes, as GCM truncates); open: false when the tag does not match (pt is then not to be
 * used). */
bool chat_gcm_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *pt, size_t n,
                   uint8_t *ct, uint8_t *tag, size_t tagLen);
bool chat_gcm_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t aadLen, const uint8_t *ct, size_t n,
                   const uint8_t *tag, size_t tagLen, uint8_t *pt);

/* The published vectors (RFC 7748 6.1 and 5.2, RFC 5869 case 1, the GCM paper's case 16) against
 * these primitives and chat_core's HKDF: how many failed (0: all good), each one's name written
 * to say(). */
int chat_crypto_selftest(void (*say)(const char *what, bool ok));

#ifdef __cplusplus
}
#endif
