/**
 * fleet_key.h - a fleet key made at random, and how strong a typed one is.
 *
 * The fleet key seals every mesh frame (AES-256-GCM, its key SHA-256 of the fleet key), signs
 * commands (HMAC-SHA256) and offers firmware. All of that is symmetric, so a quantum computer
 * halves its strength at most: a key made at random (250 bits) stays out of reach, while a typed
 * one is only as strong as it is hard to guess, and one recorded frame is enough to try guesses
 * against at leisure. So the boards make keys at random, and say when a typed one is weak.
 *
 * A made key: 50 characters of Crockford's base32 in lower case (no i, l, o or u: nothing to read
 * two ways), in ten groups of five joined by '-' ("k3x9a-..."), 59 characters, 250 bits. Every
 * character is on the Recon's keyboard without SHIFT. The app makes the same (lib/data/fleet_key.dart).
 *
 * Plain C, header only: the firmware and the host tests (test/host/fleet_key_test.cpp) share it.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define FLEET_KEY_GROUPS 10
#define FLEET_KEY_GROUP 5
#define FLEET_KEY_LEN (FLEET_KEY_GROUPS * FLEET_KEY_GROUP + FLEET_KEY_GROUPS - 1)   /* 59 */
#define FLEET_KEY_MADE_BITS (FLEET_KEY_GROUPS * FLEET_KEY_GROUP * 5)                /* 250 */
#define FLEET_KEY_STRONG_BITS 128   /* below: weak (a guess at a time, offline, is all it takes) */

static const char FLEET_KEY_ABC[33] = "0123456789abcdefghjkmnpqrstvwxyz";

/* A key from 32 random bytes (its first 250 bits), out[FLEET_KEY_LEN + 1]. */
static inline void fleet_key_make(char *out, const uint8_t rnd[32])
{
    int o = 0;
    for (int i = 0; i < FLEET_KEY_GROUPS * FLEET_KEY_GROUP; ++i) {
        if (i && i % FLEET_KEY_GROUP == 0) out[o++] = '-';
        int bit = i * 5, v = 0;
        for (int b = 0; b < 5; ++b, ++bit) v = v << 1 | ((rnd[bit >> 3] >> (7 - (bit & 7))) & 1);
        out[o++] = FLEET_KEY_ABC[v];
    }
    out[o] = '\0';
}

static inline bool fleet_key_abc(char c)
{
    return c && strchr(FLEET_KEY_ABC, c) != NULL;
}

/* Whether k is a made key (its shape: what a person would not type by chance). */
static inline bool fleet_key_is_made(const char *k)
{
    if (!k || strlen(k) != FLEET_KEY_LEN) return false;
    for (int i = 0; i < FLEET_KEY_LEN; ++i) {
        bool dash = (i + 1) % (FLEET_KEY_GROUP + 1) == 0;
        if (dash ? k[i] != '-' : !fleet_key_abc(k[i])) return false;
    }
    return true;
}

/* The bits of a key, counted the careful way: a made key's 250; a typed one's characters times
 * the bits of the set they come from (lower case, upper case, digits, the rest), a character that
 * repeats the one before or follows on from it (aa, ab, 12, 21) a quarter. A word or a name still
 * counts more than it is worth, so the bar is high (FLEET_KEY_STRONG_BITS). */
static inline int fleet_key_bits(const char *k)
{
    if (!k || !k[0]) return 0;
    if (fleet_key_is_made(k)) return FLEET_KEY_MADE_BITS;
    bool lo = false, up = false, dig = false, oth = false;
    int quarters = 0;   /* the effective length, in quarters */
    unsigned char prev = 0;
    for (const unsigned char *p = (const unsigned char *)k; *p; ++p) {
        unsigned char c = *p;
        if (c >= 'a' && c <= 'z') lo = true;
        else if (c >= 'A' && c <= 'Z') up = true;
        else if (c >= '0' && c <= '9') dig = true;
        else oth = true;
        bool run = p != (const unsigned char *)k && (c == prev || c == prev + 1 || c + 1 == prev);
        quarters += run ? 1 : 4;
        prev = c;
    }
    int pool = (lo ? 26 : 0) + (up ? 26 : 0) + (dig ? 10 : 0) + (oth ? 33 : 0);
    return (int)(quarters / 4.0 * log2((double)pool));
}

/* A key set (not empty) that falls short of FLEET_KEY_STRONG_BITS. */
static inline bool fleet_key_weak(const char *k)
{
    return k && k[0] && fleet_key_bits(k) < FLEET_KEY_STRONG_BITS;
}
