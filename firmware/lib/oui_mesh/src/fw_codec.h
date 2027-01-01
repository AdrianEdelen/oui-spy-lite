#pragma once
/*
 * fw_codec.h - zero-allocation hex and Base64 decoders for firmware staging
 * (fwdata / fwdata64). Pure C header so host unit tests exercise the exact code.
 */
#include <stddef.h>
#include <stdint.h>

static inline int fw_hex_nib(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline int fw_hex_decode(const char *hex, size_t len, uint8_t *out, size_t cap) {
    if (!hex || !out || (len & 1) != 0 || (len / 2) > cap) return -1;
    size_t n = len / 2;
    for (size_t i = 0; i < n; i++) {
        int hi = fw_hex_nib(hex[i * 2]);
        int lo = fw_hex_nib(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)n;
}

static inline int fw_b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static inline int fw_b64_decode(const char *b64, size_t len, uint8_t *out, size_t cap) {
    if (!b64 || !out || (len % 4) != 0) return -1;
    size_t n = 0;
    for (size_t i = 0; i < len; i += 4) {
        unsigned char c0 = (unsigned char)b64[i];
        unsigned char c1 = (unsigned char)b64[i + 1];
        unsigned char c2 = (unsigned char)b64[i + 2];
        unsigned char c3 = (unsigned char)b64[i + 3];
        int v0 = fw_b64_val(c0);
        int v1 = fw_b64_val(c1);
        if (v0 < 0 || v1 < 0) return -1;
        bool p2 = (c2 == '=');
        bool p3 = (c3 == '=');
        if ((p2 || p3) && i + 4 != len) return -1;
        if (p2 && !p3) return -1;
        if (p2 && p3) {
            if ((v1 & 0x0F) != 0) return -1;
            if (n + 1 > cap) return -1;
            out[n++] = (uint8_t)((v0 << 2) | (v1 >> 4));
        } else if (p3) {
            int v2 = fw_b64_val(c2);
            if (v2 < 0 || (v2 & 0x03) != 0) return -1;
            if (n + 2 > cap) return -1;
            out[n++] = (uint8_t)((v0 << 2) | (v1 >> 4));
            out[n++] = (uint8_t)(((v1 & 0x0F) << 4) | (v2 >> 2));
        } else {
            int v2 = fw_b64_val(c2);
            int v3 = fw_b64_val(c3);
            if (v2 < 0 || v3 < 0) return -1;
            if (n + 3 > cap) return -1;
            out[n++] = (uint8_t)((v0 << 2) | (v1 >> 4));
            out[n++] = (uint8_t)(((v1 & 0x0F) << 4) | (v2 >> 2));
            out[n++] = (uint8_t)(((v2 & 0x03) << 6) | v3);
        }
    }
    return (int)n;
}
