// ride_test: the nodes riding with a board (lib/oui_mesh/src/ride_core.c). A POS body with its
// riders built and read back; an older board's body, padding, a body cut short and a count past
// RIDE_MAX each read as no riders; node ids as the fleet writes them; the list's add and del (no
// doubles, never the board itself, RIDE_MAX at most); the kept copy read back, or refused.
#include <cstdio>
#include <cstring>

#include "ride_core.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);      \
        }                                                           \
    } while (0)

int main()
{
    uint8_t body[64];
    memset(body, 0xAB, sizeof body);
    const uint8_t *ids = nullptr;

    // an older board's POS: its 18 bytes and nothing after
    CHECK(ride_riders(body, RIDE_POS_BODY, &ids) == 0 && ids == nullptr);
    // padding after it (a count of 0)
    body[RIDE_POS_BODY] = 0;
    CHECK(ride_riders(body, 40, &ids) == 0);

    // two riders put after the position and read back
    uint8_t two[RIDE_MAX][3] = {{0xAD, 0x54, 0x84}, {0x11, 0x22, 0x33}};
    size_t n = ride_pack(body, sizeof body, two, 2);
    CHECK(n == RIDE_POS_BODY + 1 + 6);
    CHECK(ride_riders(body, n, &ids) == 2 && ids && memcmp(ids, two, 6) == 0);
    CHECK(body[0] == 0xAB && body[17] == 0xAB);   // the position before them is left as it was
    // cut short of the count it says
    CHECK(ride_riders(body, n - 1, &ids) == 0);
    // a count past RIDE_MAX
    body[RIDE_POS_BODY] = RIDE_MAX + 1;
    CHECK(ride_riders(body, sizeof body, &ids) == 0);
    // no room for them, or none: the body as it was
    CHECK(ride_pack(body, RIDE_POS_BODY + 6, two, 2) == RIDE_POS_BODY);
    CHECK(ride_pack(body, sizeof body, two, 0) == RIDE_POS_BODY);
    CHECK(ride_pack(body, sizeof body, nullptr, 0) == RIDE_POS_BODY);

    // RIDE_MAX of them: 43 bytes, inside the mesh's smallest sealed frame with its header
    uint8_t full[RIDE_MAX][3];
    for (int i = 0; i < RIDE_MAX; i++) full[i][0] = 0x50, full[i][1] = 0x60, full[i][2] = (uint8_t)i;
    n = ride_pack(body, sizeof body, full, RIDE_MAX);
    CHECK(n == 43);
    CHECK(ride_riders(body, n, &ids) == RIDE_MAX && memcmp(ids + 3 * (RIDE_MAX - 1), full[RIDE_MAX - 1], 3) == 0);

    // node ids as the fleet writes them
    uint8_t id[3];
    CHECK(ride_id("AD5484", id) && id[0] == 0xAD && id[1] == 0x54 && id[2] == 0x84);
    CHECK(ride_id("ad5484", id) && id[0] == 0xAD);
    CHECK(!ride_id("AD548", id) && !ride_id("AD54845", id) && !ride_id("AD54G4", id) && !ride_id("", id) && !ride_id(nullptr, id));

    // the list
    uint8_t l[RIDE_MAX][3];
    uint8_t cnt = 0;
    const uint8_t self[3] = {0x49, 0x70, 0x9C}, a[3] = {0xAD, 0x54, 0x84}, b[3] = {0x11, 0x22, 0x33};
    CHECK(ride_add(l, &cnt, a, self) == 1 && cnt == 1);
    CHECK(ride_add(l, &cnt, a, self) == 0 && cnt == 1);       // no doubles
    CHECK(ride_add(l, &cnt, self, self) == -2 && cnt == 1);   // never the board itself
    CHECK(ride_add(l, &cnt, b, self) == 1 && cnt == 2);
    CHECK(ride_del(l, &cnt, a) == 1 && cnt == 1 && memcmp(l[0], b, 3) == 0);   // the rest move up
    CHECK(ride_del(l, &cnt, a) == 0 && cnt == 1);
    for (int i = 0; i < RIDE_MAX + 2; i++) {
        uint8_t x[3] = {0x70, 0x00, (uint8_t)i};
        ride_add(l, &cnt, x, self);
    }
    CHECK(cnt == RIDE_MAX);
    const uint8_t y[3] = {0x71, 0, 0};
    CHECK(ride_add(l, &cnt, y, self) == -1 && cnt == RIDE_MAX);   // full

    // the kept copy (n, then the ids)
    uint8_t k[1 + RIDE_MAX * 3];
    k[0] = 2;
    memcpy(k + 1, two, 6);
    uint8_t back[RIDE_MAX][3];
    CHECK(ride_load(back, k, 7) == 2 && memcmp(back, two, 6) == 0);
    CHECK(ride_load(back, k, 6) == 0);   // cut short
    CHECK(ride_load(back, k, 8) == 0);   // a byte too many
    k[0] = RIDE_MAX + 1;
    CHECK(ride_load(back, k, sizeof k) == 0);
    k[0] = 0;
    CHECK(ride_load(back, k, 1) == 0);   // an empty list: no riders (rb_gps tells it from a broken copy)
    CHECK(ride_load(back, nullptr, 0) == 0);

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
