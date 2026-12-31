/*
 * ride_core.c - the nodes riding with a board (ride_core.h).
 */
#include "ride_core.h"

#include <string.h>

uint8_t ride_riders(const uint8_t *body, size_t len, const uint8_t **ids)
{
    *ids = 0;
    if (!body || len < RIDE_POS_BODY + 1) return 0;
    uint8_t n = body[RIDE_POS_BODY];
    if (n == 0 || n > RIDE_MAX || len < RIDE_POS_BODY + 1 + (size_t)n * 3) return 0;
    *ids = body + RIDE_POS_BODY + 1;
    return n;
}

size_t ride_pack(uint8_t *b, size_t cap, const uint8_t (*ids)[3], uint8_t n)
{
    if (n == 0 || n > RIDE_MAX || cap < RIDE_POS_BODY + 1 + (size_t)n * 3) return RIDE_POS_BODY;
    b[RIDE_POS_BODY] = n;
    memcpy(b + RIDE_POS_BODY + 1, ids, (size_t)n * 3);
    return RIDE_POS_BODY + 1 + (size_t)n * 3;
}

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int ride_id(const char *s, uint8_t out[3])
{
    if (!s || strlen(s) != 6) return 0;
    for (int i = 0; i < 3; i++) {
        int h = hexv(s[2 * i]), l = hexv(s[2 * i + 1]);
        if (h < 0 || l < 0) return 0;
        out[i] = (uint8_t)(h << 4 | l);
    }
    return 1;
}

int ride_add(uint8_t (*ids)[3], uint8_t *n, const uint8_t id[3], const uint8_t self[3])
{
    if (self && memcmp(id, self, 3) == 0) return -2;
    for (uint8_t i = 0; i < *n; i++)
        if (memcmp(ids[i], id, 3) == 0) return 0;
    if (*n >= RIDE_MAX) return -1;
    memcpy(ids[*n], id, 3);
    (*n)++;
    return 1;
}

int ride_del(uint8_t (*ids)[3], uint8_t *n, const uint8_t id[3])
{
    for (uint8_t i = 0; i < *n; i++) {
        if (memcmp(ids[i], id, 3) != 0) continue;
        memmove(ids[i], ids[i + 1], (size_t)(*n - i - 1) * 3);
        (*n)--;
        return 1;
    }
    return 0;
}

uint8_t ride_load(uint8_t (*ids)[3], const uint8_t *b, size_t len)
{
    if (!b || len < 1) return 0;
    uint8_t n = b[0];
    if (n > RIDE_MAX || len != 1 + (size_t)n * 3) return 0;
    memcpy(ids, b + 1, (size_t)n * 3);
    return n;
}
