// Host stand-in for mbedTLS's SHA-256 (test/host/mesh_ota_test.cpp, which holds a plain FIPS 180-4
// one and checks it against the standard's vectors).
#pragma once
#include <cstddef>
#include <cstdint>

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    size_t n;
} mbedtls_sha256_context;

void mbedtls_sha256_init(mbedtls_sha256_context *c);
void mbedtls_sha256_free(mbedtls_sha256_context *c);
int mbedtls_sha256_starts(mbedtls_sha256_context *c, int is224);
int mbedtls_sha256_update(mbedtls_sha256_context *c, const unsigned char *d, size_t n);
int mbedtls_sha256_finish(mbedtls_sha256_context *c, unsigned char out[32]);
int mbedtls_sha256(const unsigned char *d, size_t n, unsigned char out[32], int is224);
