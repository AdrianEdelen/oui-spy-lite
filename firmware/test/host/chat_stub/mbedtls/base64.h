// chat_svc_test's base64 (mbedtls's two calls).
#pragma once
#include <cstddef>
#include <cstring>
inline int mbedtls_base64_encode(unsigned char *d, size_t dl, size_t *ol, const unsigned char *s, size_t sl)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = (sl + 2) / 3 * 4;
    if (dl < need + 1) { *ol = need + 1; return -0x2A; }
    size_t o = 0;
    for (size_t i = 0; i < sl; i += 3) {
        unsigned v = s[i] << 16 | (i + 1 < sl ? s[i + 1] << 8 : 0) | (i + 2 < sl ? s[i + 2] : 0);
        d[o++] = t[v >> 18 & 63]; d[o++] = t[v >> 12 & 63];
        d[o++] = i + 1 < sl ? t[v >> 6 & 63] : '=';
        d[o++] = i + 2 < sl ? t[v & 63] : '=';
    }
    d[o] = 0; *ol = o; return 0;
}
inline int mbedtls_base64_decode(unsigned char *d, size_t dl, size_t *ol, const unsigned char *s, size_t sl)
{
    auto val = [](unsigned char c) -> int { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '+') return 62; if (c == '/') return 63; return -1; };
    size_t o = 0; unsigned acc = 0; int bits = 0;
    unsigned char tmp[4096];
    for (size_t i = 0; i < sl; ++i) {
        if (s[i] == '=') break;
        int v = val(s[i]); if (v < 0) return -0x2C;
        acc = acc << 6 | v; bits += 6;
        if (bits >= 8) { bits -= 8; tmp[o++] = (unsigned char)(acc >> bits); }
    }
    if (o > dl) { *ol = o; return -0x2A; }
    memcpy(d, tmp, o); *ol = o; return 0;
}
