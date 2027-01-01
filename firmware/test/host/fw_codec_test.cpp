#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "fw_codec.h"

static int g_checks = 0;
static int g_fail = 0;

#define CHECK(cond, msg, ...)                                                                        \
    do {                                                                                             \
        g_checks++;                                                                                  \
        if (!(cond)) {                                                                               \
            g_fail++;                                                                                \
            std::printf("FAIL: " msg "\n", ##__VA_ARGS__);                                           \
        }                                                                                            \
    } while (0)

static std::string to_hex(const std::vector<uint8_t> &in, bool upper) {
    const char *d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string out;
    out.reserve(in.size() * 2);
    for (uint8_t b : in) {
        out.push_back(d[(b >> 4) & 0xF]);
        out.push_back(d[b & 0xF]);
    }
    return out;
}

static std::string to_b64(const std::vector<uint8_t> &in) {
    static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= in.size()) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out.push_back(t[(v >> 18) & 63]);
        out.push_back(t[(v >> 12) & 63]);
        out.push_back(t[(v >> 6) & 63]);
        out.push_back(t[v & 63]);
        i += 3;
    }
    size_t rem = in.size() - i;
    if (rem == 1) {
        uint32_t v = (uint32_t)in[i] << 16;
        out.push_back(t[(v >> 18) & 63]);
        out.push_back(t[(v >> 12) & 63]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
        out.push_back(t[(v >> 18) & 63]);
        out.push_back(t[(v >> 12) & 63]);
        out.push_back(t[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

static std::vector<uint8_t> pattern(size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++) v[i] = (uint8_t)((i * 7 + (i >> 3)) & 0xFF);
    return v;
}

int main() {
    // Round-trip all 256 byte values and requested lengths for hex (lower & upper) and Base64.
    const size_t lens[] = {1, 2, 3, 4, 256, 512, 1024, 4096};
    std::vector<uint8_t> out(4096);

    for (size_t len : lens) {
        std::vector<uint8_t> src = (len == 256) ? std::vector<uint8_t>(256) : pattern(len);
        if (len == 256) {
            for (size_t i = 0; i < 256; i++) src[i] = (uint8_t)i;
        }

        // Hex lowercase & uppercase
        for (bool upper : {false, true}) {
            std::string h = to_hex(src, upper);
            std::fill(out.begin(), out.end(), 0xAA);
            int n = fw_hex_decode(h.data(), h.size(), out.data(), out.size());
            CHECK(n == (int)len, "hex len=%zu upper=%d returned %d", len, upper ? 1 : 0, n);
            CHECK(std::memcmp(out.data(), src.data(), len) == 0, "hex data mismatch len=%zu upper=%d", len, upper ? 1 : 0);
        }

        // Base64
        std::string b = to_b64(src);
        std::fill(out.begin(), out.end(), 0x55);
        int n = fw_b64_decode(b.data(), b.size(), out.data(), out.size());
        CHECK(n == (int)len, "b64 len=%zu returned %d", len, n);
        CHECK(std::memcmp(out.data(), src.data(), len) == 0, "b64 data mismatch len=%zu", len);
    }

    // Valid padding variants
    uint8_t small[8];
    CHECK(fw_b64_decode("AA==", 4, small, sizeof(small)) == 1 && small[0] == 0x00, "b64 == valid");
    CHECK(fw_b64_decode("Zg==", 4, small, sizeof(small)) == 1 && small[0] == 'f', "b64 'f'");
    CHECK(fw_b64_decode("Zm8=", 4, small, sizeof(small)) == 2 && small[0] == 'f' && small[1] == 'o', "b64 'fo'");
    CHECK(fw_b64_decode("Zm9v", 4, small, sizeof(small)) == 3 && std::memcmp(small, "foo", 3) == 0, "b64 'foo'");

    // Invalid Base64 cases
    CHECK(fw_b64_decode("=A==", 4, small, sizeof(small)) == -1, "b64 leading = rejected");
    CHECK(fw_b64_decode("AB==", 4, small, sizeof(small)) == -1, "b64 nonzero trailing bits (==) rejected");
    CHECK(fw_b64_decode("AAB=", 4, small, sizeof(small)) == -1, "b64 nonzero trailing bits (=) rejected");
    CHECK(fw_b64_decode("AA=A", 4, small, sizeof(small)) == -1, "b64 p2 without p3 rejected");
    CHECK(fw_b64_decode("AA==AAAA", 8, small, sizeof(small)) == -1, "b64 mid-stream == rejected");
    CHECK(fw_b64_decode("AAA=AAAA", 8, small, sizeof(small)) == -1, "b64 mid-stream = rejected");
    CHECK(fw_b64_decode("AAA", 3, small, sizeof(small)) == -1, "b64 non-multiple-of-4 rejected");
    CHECK(fw_b64_decode("AA$A", 4, small, sizeof(small)) == -1, "b64 illegal char rejected");
    CHECK(fw_b64_decode("AA A", 4, small, sizeof(small)) == -1, "b64 space rejected");
    CHECK(fw_b64_decode("Zm9v", 4, small, 2) == -1, "b64 cap overflow (3) rejected");
    CHECK(fw_b64_decode("Zm8=", 4, small, 1) == -1, "b64 cap overflow (2) rejected");
    CHECK(fw_b64_decode("Zg==", 4, small, 0) == -1, "b64 cap overflow (1) rejected");
    CHECK(fw_b64_decode(nullptr, 4, small, 4) == -1, "b64 null src rejected");
    CHECK(fw_b64_decode("Zm9v", 4, nullptr, 4) == -1, "b64 null dst rejected");

    // Empty inputs decode to 0 bytes cleanly
    CHECK(fw_b64_decode("", 0, small, sizeof(small)) == 0, "b64 empty returns 0");
    CHECK(fw_hex_decode("", 0, small, sizeof(small)) == 0, "hex empty returns 0");

    // Invalid hex cases
    CHECK(fw_hex_decode("a", 1, small, sizeof(small)) == -1, "hex odd len rejected");
    CHECK(fw_hex_decode("abc", 3, small, sizeof(small)) == -1, "hex odd len 3 rejected");
    CHECK(fw_hex_decode("zz", 2, small, sizeof(small)) == -1, "hex invalid chars rejected");
    CHECK(fw_hex_decode("0g", 2, small, sizeof(small)) == -1, "hex invalid low nibble rejected");
    CHECK(fw_hex_decode("g0", 2, small, sizeof(small)) == -1, "hex invalid high nibble rejected");
    CHECK(fw_hex_decode("010203", 6, small, 2) == -1, "hex cap overflow rejected");
    CHECK(fw_hex_decode(nullptr, 2, small, 2) == -1, "hex null src rejected");
    CHECK(fw_hex_decode("00", 2, nullptr, 2) == -1, "hex null dst rejected");

    // Mixed-case hex
    CHECK(fw_hex_decode("aB0fF9", 6, small, sizeof(small)) == 3 &&
              small[0] == 0xAB && small[1] == 0x0F && small[2] == 0xF9,
          "hex mixed case");

    if (g_fail) {
        std::printf("FAIL fw_codec_test: %d of %d checks failed\n", g_fail, g_checks);
        return 1;
    }
    std::printf("PASS fw_codec_test (%d checks)\n", g_checks);
    return 0;
}
