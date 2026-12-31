// fleet_key_test - a fleet key made at random and the strength of a typed one
// (lib/oui_mesh/src/fleet_key.h): a made key's shape (59 characters, ten groups of five, every
// character on the Recon's keyboard without SHIFT, accepted by rbmesh_set_key's 8-63 / no spaces),
// its 250 bits all used (every character of the alphabet at every place), two never the same; what
// counts as made (one character off, a wrong dash, upper case: not); typed keys weak and strong.
#include "fleet_key.h"

#include <cstdint>
#include <cstdio>
#include <random>
#include <set>
#include <string>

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

// rb_mesh.cpp rbmesh_set_key's own rule
static bool settable(const char *k)
{
    size_t n = strlen(k);
    return !n || (n >= 8 && n <= 63 && !strchr(k, ' '));
}

int main()
{
    std::mt19937_64 rng(20261204);
    auto rnd32 = [&](uint8_t r[32]) {
        for (int i = 0; i < 32; ++i) r[i] = (uint8_t)rng();
    };

    // the alphabet: 32 symbols, none twice, none to read two ways, all on the keyboard's lower layout
    const char *kb = "1234567890qwertyuiopasdfghjkl-zxcvbnm_.@";
    CHECK(strlen(FLEET_KEY_ABC) == 32, "alphabet %zu", strlen(FLEET_KEY_ABC));
    for (int i = 0; i < 32; ++i) {
        CHECK(strchr(kb, FLEET_KEY_ABC[i]) != nullptr, "'%c' not on the keyboard without SHIFT", FLEET_KEY_ABC[i]);
        CHECK(!strchr("ilou", FLEET_KEY_ABC[i]), "'%c' reads two ways", FLEET_KEY_ABC[i]);
        for (int j = i + 1; j < 32; ++j) CHECK(FLEET_KEY_ABC[i] != FLEET_KEY_ABC[j], "'%c' twice", FLEET_KEY_ABC[i]);
    }
    CHECK(strchr(kb, '-') != nullptr, "the dash is on the keyboard");

    // made keys: shape, settable, made, strong, all different, every symbol at every place
    std::set<std::string> seen;
    static int at[50][32];
    for (int n = 0; n < 20000; ++n) {
        uint8_t r[32];
        rnd32(r);
        char k[FLEET_KEY_LEN + 1];
        memset(k, 'Z', sizeof k);
        fleet_key_make(k, r);
        CHECK(strlen(k) == FLEET_KEY_LEN && FLEET_KEY_LEN == 59, "length %zu", strlen(k));
        CHECK(settable(k), "made key refused by rbmesh_set_key: %s", k);
        CHECK(fleet_key_is_made(k), "made key not seen as made: %s", k);
        CHECK(fleet_key_bits(k) == 250 && !fleet_key_weak(k), "made key %d bits", fleet_key_bits(k));
        CHECK(seen.insert(k).second, "the same key twice: %s", k);
        int s = 0;
        for (int i = 0; i < FLEET_KEY_LEN; ++i) {
            if ((i + 1) % 6 == 0) {
                CHECK(k[i] == '-', "no dash at %d: %s", i, k);
                continue;
            }
            const char *p = strchr(FLEET_KEY_ABC, k[i]);
            CHECK(p != nullptr, "'%c' not in the alphabet", k[i]);
            if (p) at[s][p - FLEET_KEY_ABC]++;
            s++;
        }
    }
    int missing = 0;
    for (int s = 0; s < 50; ++s)
        for (int v = 0; v < 32; ++v) missing += at[s][v] == 0;
    CHECK(missing == 0, "%d symbol/place pairs never made: bits not all used", missing);

    // the bits taken in order: all zeros, all ones, one bit at a time
    {
        uint8_t z[32] = { 0 }, o[32];
        memset(o, 0xFF, 32);
        char k[FLEET_KEY_LEN + 1];
        fleet_key_make(k, z);
        CHECK(strcmp(k, "00000-00000-00000-00000-00000-00000-00000-00000-00000-00000") == 0, "zeros: %s", k);
        fleet_key_make(k, o);
        CHECK(strcmp(k, "zzzzz-zzzzz-zzzzz-zzzzz-zzzzz-zzzzz-zzzzz-zzzzz-zzzzz-zzzzz") == 0, "ones: %s", k);
        uint8_t b[32] = { 0 };
        b[0] = 0x80;   // the first bit: the first symbol's top bit (16 = 'g')
        fleet_key_make(k, b);
        CHECK(k[0] == 'g' && k[1] == '0', "first bit: %s", k);
        memset(b, 0, 32);
        b[31] = 0x3F;  // the last 6 bits: past the 250 used, the key does not change
        fleet_key_make(k, b);
        CHECK(strcmp(k, "00000-00000-00000-00000-00000-00000-00000-00000-00000-00000") == 0, "bits past 250 used: %s", k);
        b[31] = 0x40;  // bit 249: the last symbol's lowest
        fleet_key_make(k, b);
        CHECK(k[58] == '1', "bit 249: %s", k);
    }

    // not made: one off in every way
    {
        uint8_t r[32];
        rnd32(r);
        char k[FLEET_KEY_LEN + 1];
        fleet_key_make(k, r);
        std::string m = k;
        CHECK(!fleet_key_is_made(m.substr(0, 58).c_str()), "short");
        CHECK(!fleet_key_is_made((m + "a").c_str()), "long");
        std::string u = m;
        u[0] = (char)toupper(u[0]) == u[0] ? 'A' : (char)toupper(u[0]);
        CHECK(!fleet_key_is_made(u.c_str()), "upper case");
        std::string d = m;
        d[5] = 'a';
        CHECK(!fleet_key_is_made(d.c_str()), "dash replaced");
        std::string x = m;
        x[6] = 'o';
        CHECK(!fleet_key_is_made(x.c_str()), "an o");
        x[6] = '-';
        CHECK(!fleet_key_is_made(x.c_str()), "a dash in a group");
        CHECK(!fleet_key_is_made(nullptr) && !fleet_key_is_made(""), "nothing");
    }

    // typed keys
    struct {
        const char *k;
        bool weak;
    } typed[] = {
        { "password", true },
        { "password123", true },
        { "Password123!", true },
        { "Tr0ub4dor&3", true },
        { "correcthorsebatterystaple", true },                     // four words: far less than it looks
        { "ouispyfleet2026", true },
        { "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", true },
        { "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRS", true },   // runs count half
        { "12345678901234567890123456789012345678901234567890", true },
        { "Xq7#vN2$pL9@wR4&kT8!mZ3*", false },                     // 24 random, every set: 157
        { "f8Kd2QmZ7xLp4RtV9bNc6WsH3jYg5", false },                // 29 random letters and digits
        { "k9x3m-a7d2q-z8w4e-r6t1y", false },                      // a part of a made key, typed
    };
    for (auto &t : typed) {
        int b = fleet_key_bits(t.k);
        CHECK(fleet_key_weak(t.k) == t.weak, "\"%s\": %d bits, %s", t.k, b, t.weak ? "should be weak" : "should not be weak");
        CHECK(!fleet_key_is_made(t.k), "\"%s\" seen as made", t.k);
    }
    CHECK(fleet_key_bits("") == 0 && !fleet_key_weak("") && !fleet_key_weak(nullptr), "no key: not weak, nothing to say");

    // a made key with one change is typed: its bits fall back to the count (still strong: 58 characters)
    {
        uint8_t r[32];
        rnd32(r);
        char k[FLEET_KEY_LEN + 1];
        fleet_key_make(k, r);
        k[0] = k[0] == 'A' ? 'B' : 'A';
        CHECK(!fleet_key_is_made(k) && !fleet_key_weak(k), "an edited made key: %d bits", fleet_key_bits(k));
    }

    printf("%ld checks, %ld failed: 20000 made keys, %zu typed\n", checks, fails, sizeof typed / sizeof typed[0]);
    return fails ? 1 : 0;
}
