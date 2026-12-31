// ble_pin_test.cpp - the PIN a phone types to pair (lib/recon_link/src/ble_pin_core.h): what counts as
// one (six digits, not starting with 0, and nothing else), the owner's own asked for while one is set,
// held after three wrong tries and asked for again once a phone pairs or it is set again, wrong tries at
// the board's PIN never counted; and someone learning it a bit a try, who gets three wrong ones and no more.
//
//   test/host/run_tests.sh
#include "ble_pin_core.h"

#include <stdio.h>
#include <stdlib.h>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

static void parse(void)
{
    static const struct { const char *s; uint32_t v; } k[] = {
        { "246810", 246810 }, { "100000", 100000 }, { "999999", 999999 }, { "123456", 123456 },
        { "012345", 0 }, { "000000", 0 }, { "099999", 0 },              // starting with 0
        { "", 0 }, { "1", 0 }, { "12345", 0 }, { "1234567", 0 },        // not six
        { "12 456", 0 }, { " 123456", 0 }, { "123456 ", 0 }, { "123456\n", 0 },
        { "-12345", 0 }, { "+12345", 0 }, { "12345a", 0 }, { "0x1234", 0 }, { "1234.5", 0 }, { "-", 0 },
        { "4294967296", 0 }, { "18446744073709551616123456", 0 },       // past 32 and 64 bits
    };
    for (const auto &t : k) CHECK(ble_pin_parse(t.s) == t.v, "\"%s\" read as %u", t.s, ble_pin_parse(t.s));
    CHECK(ble_pin_parse(NULL) == 0, "nothing typed");
    for (uint32_t v = 0; v < 1000000; v += 7) {
        char s[8];
        snprintf(s, sizeof s, "%06u", v);
        CHECK(ble_pin_parse(s) == (v >= 100000 ? v : 0), "%s read as %u", s, ble_pin_parse(s));
    }
}

static void owner(void)
{
    ble_pin_t p = {};
    CHECK(!ble_pin_asks_own(&p) && !ble_pin_held(&p), "none set: the board's PIN");
    for (int i = 0; i < 300; i++) ble_pin_wrong(&p, false);
    CHECK(!ble_pin_held(&p) && p.wrong == 0, "wrong tries at the board's PIN counted: %d", p.wrong);

    CHECK(!ble_pin_set(&p, 99999) && !ble_pin_set(&p, 1000000) && !ble_pin_set(&p, 1) && p.own == 0, "no PIN taken: %u", p.own);
    CHECK(ble_pin_set(&p, 246810) && ble_pin_asks_own(&p) && p.own == 246810, "set");
    CHECK(!ble_pin_set(&p, 99999) && p.own == 246810, "one that is no PIN changed it to %u", p.own);

    ble_pin_wrong(&p, true);
    ble_pin_wrong(&p, true);
    CHECK(ble_pin_asks_own(&p) && !ble_pin_held(&p), "two typed wrong: still asked for");
    ble_pin_paired(&p);
    ble_pin_wrong(&p, true);
    ble_pin_wrong(&p, true);
    CHECK(ble_pin_asks_own(&p), "a phone paired in between: the count from there");
    ble_pin_wrong(&p, true);
    CHECK(ble_pin_held(&p) && !ble_pin_asks_own(&p) && p.own == 246810, "the third: held, and kept");
    for (int i = 0; i < 1000; i++) ble_pin_wrong(&p, i & 1);
    CHECK(ble_pin_held(&p), "held however many more (the count never wraps): %d", p.wrong);
    ble_pin_paired(&p);
    CHECK(ble_pin_asks_own(&p), "a phone paired with the PIN on the screen: asked for again");

    for (int i = 0; i < 3; i++) ble_pin_wrong(&p, true);
    CHECK(ble_pin_set(&p, 246810) && ble_pin_asks_own(&p), "held, then set again, the same one: asked for");
    for (int i = 0; i < 3; i++) ble_pin_wrong(&p, true);
    CHECK(ble_pin_set(&p, 0) && !ble_pin_held(&p) && !ble_pin_asks_own(&p), "held, then none of its own: the board's");
}

/* Someone who learns a PIN a bit a try (LE Secure Connections, 20 bits, the lowest first): a wrong bit
 * ends the try and says what the bit is; after a right one they may go on or leave uncounted. Against a
 * PIN that stays the same and is never held, about ten wrong tries find it; here they get three. */
static void stranger(void)
{
    srand(1);
    int found = 0, most = 0, open_found = 0;
    const int runs = 20000;
    for (int r = 0; r < runs; r++) {
        const uint32_t pin = 100000u + (uint32_t)(rand() % 900000);
        ble_pin_t p = {};
        ble_pin_set(&p, pin);
        uint32_t known = 0;
        int bits = 0, wrong = 0;
        while (bits < 20 && ble_pin_asks_own(&p)) {
            uint32_t guess = (uint32_t)(rand() & 1), bit = pin >> bits & 1;
            if (guess != bit) {
                ble_pin_wrong(&p, true);
                wrong++;
            }
            known |= bit << bits;
            bits++;
        }
        if (bits == 20) {
            CHECK(known == pin, "learned %u for %u", known, pin);
            found++;
        }
        if (wrong > most) most = wrong;
        open_found++;                               /* (never held, the same stranger always has it) */
    }
    CHECK(most == BLE_PIN_TRIES, "wrong tries a stranger got: %d", most);
    CHECK(found * 1000 < open_found, "a stranger found the PIN %d times in %d before it was held", found, runs);
}

int main(void)
{
    parse();
    owner();
    stranger();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
