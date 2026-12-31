// sd_wake_test.cpp - the first words to a microSD card (lib/recon_shell/src/sd_wake_core.h), against one in C, bit by bit:
// just powered up, idle, cut off at any byte of a block it sends or is given, one or a run of them, busy, or not there.
//
//   test/host/run_tests.sh
#include "sd_wake_core.h"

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

/* A card on the bus, as deaf as one may be: within a block and while it is busy it hears no command, but for the CMD12 that
 * ends a run of blocks it sends. */
struct Card {
    enum { NONE, SD, SPI } mode = SPI;
    enum { READY, SENDS, TAKES, BUSY } at = READY;
    bool run = false;                   /* ... a run of blocks */
    int left = 0;                       /* of the block, or of its being busy; < 0: that many bytes before the next one */
    uint8_t data = 0;                   /* what the block it sends is full of */
    bool low = false;                   /* its CS */
    bool idle = false;                  /* it was told to start over */
    long clocked = 0, slack = 0;        /* bytes in all; those before its first command with its CS high */
    uint64_t bits = ~0ull;              /* what it was sent last, bit by bit */
    int answer = -1, wait = 0;
    int deaf = 0;                       /* CMD0s it lets pass first (some cards) */
    bool spoiled = false;               /* a block written to it that nobody sent */

    void cs(bool l)
    {
        if (low && !l) bits = ~0ull, answer = -1;
        low = l;
    }
    uint8_t byte(uint8_t in)
    {
        ++clocked;
        if (mode == NONE) return 0xff;
        if (mode == SPI && !low) return 0xff;
        if (mode == SD && !low && !idle) ++slack;
        uint8_t out = 0xff;
        if (mode == SPI && at == SENDS) {
            bool stop = false;
            for (int i = 7; i >= 0 && run; --i)
                stop |= ((bits = bits << 1 | (in >> i & 1)) & 0xffffffffffffull) == 0x4c0000000061ull;
            if (stop) { run = false; at = BUSY; left = 5; return data; }
            if (left > 0) {
                --left;
                return data;
            }
            if (!run) at = READY;
            else if (++left > 0) left = 514;                                    /* the next block, after a few bytes */
            else return 0xff;
            if (run) return 0xfe;
        } else if (mode == SPI && at == TAKES) {
            if (left > 0) {
                if (--left == 0) { at = BUSY; left = 40; return 0x0b; }         /* its check is wrong: refused */
                return 0xff;
            }
            if (in == (run ? 0xfc : 0xfe)) { left = 514; spoiled = true; return 0xff; }
            if (run && in == 0xfd) { run = false; at = BUSY; left = 300; return 0xff; }
            if (run) return 0xff;                                               /* (it heeds nothing else) */
        } else if (mode == SPI && at == BUSY) {
            if (--left <= 0) at = run ? TAKES : READY, left = 0, bits = ~0ull;
            return 0x00;
        }
        if (answer >= 0) {
            if (wait-- > 0) return 0xff;
            out = (uint8_t)answer;
            answer = -1;
            return out;
        }
        for (int i = 7; i >= 0; --i) {
            bits = bits << 1 | (in >> i & 1);
            if ((bits & 0xffffffffffffull) == 0x400000000095ull) {              /* CMD0, whole */
                if (mode == SD && (!low || slack < 10)) { bits = ~0ull; continue; }
                if (deaf-- > 0) { bits = ~0ull; continue; }
                mode = SPI;
                idle = true;
                at = READY;
                answer = 0x01;
                wait = rand() % 8;
                bits = ~0ull;
            }
        }
        return out;
    }
};

struct Io {
    Card *c;
    void cs(bool low) { c->cs(low); }
    void bytes(uint8_t *b) { for (int i = 0; i < SD_WAKE_N; ++i) b[i] = c->byte(b[i]); }
};

static long most;
static int tries;
static void comes_round(Card c, const char *what, int at)
{
    Io io = { &c };
    SdWake w;
    const bool ok = sd_wake(io, &w);
    CHECK(ok, "%s at %d: not idle after %d tries", what, at, w.tries);
    CHECK(!ok || (c.mode == Card::SPI && c.at == Card::READY), "%s at %d: said to be idle, and still at it", what, at);
    CHECK(!c.low, "%s at %d: its CS left low", what, at);
    CHECK(!c.spoiled, "%s at %d: a block was written to it", what, at);
    if (c.clocked > most) most = c.clocked;
    if (w.tries > tries) tries = w.tries;
}

int main()
{
    srand(1);
    for (int i = 0; i < 200; ++i) {
        Card c;
        comes_round(c, "idle", i);
        c.mode = Card::SD;
        comes_round(c, "powered up", i);
        c.bits = (uint64_t)rand() << 20 ^ (uint64_t)rand();             /* in the middle of what it took for a command */
        comes_round(c, "powered up, the panel heard", i);
        c.deaf = 1 + i % 2;
        comes_round(c, "powered up, slow to hear", i);
    }
    for (int left = 1; left <= 514; ++left)
        for (int run = 0; run < 2; ++run) {
            static const uint8_t k_data[] = { 0x00, 0xff, 0x01, 0x05, 0x55, 0xaa, 0x7f };
            for (uint8_t d : k_data) {
                Card c;
                c.at = Card::SENDS, c.run = run, c.left = left, c.data = d;
                comes_round(c, run ? "sending a run" : "sending", left);
            }
            Card c;
            c.at = Card::TAKES, c.run = run, c.left = left;
            comes_round(c, run ? "taking a run" : "taking", left);
            if (run) {
                c.left = 0;
                comes_round(c, "between the blocks of a run it takes", left);
            }
            Card b;
            b.at = Card::BUSY, b.left = left * 4;
            comes_round(b, "busy", left * 4);
        }
    {
        Card c;
        c.mode = Card::NONE;
        Io io = { &c };
        SdWake w;
        CHECK(!sd_wake(io, &w), "no card, and one is idle");
        CHECK(!w.heard && w.first == 0xff && w.tries == SD_WAKE_NONE, "no card: %d tries, first %02x", w.tries, w.first);
        CHECK(c.clocked <= 1250, "no card: %ld bytes for it", c.clocked);       /* 25 ms at 400 kHz */
        struct Low { void cs(bool) {} void bytes(uint8_t *b) { memset(b, 0, SD_WAKE_N); } } low;
        CHECK(!sd_wake(low, &w), "its line held low, and it is idle");
        CHECK(w.heard && w.first == 0 && w.tries == SD_WAKE_TRIES, "its line held low: %d tries", w.tries);
    }
    printf("%d checks, %d failed: %d tries and %ld bytes at most (%.0f ms at 400 kHz)\n", checks, fails, tries, most, most * 8 / 400.0);
    return fails ? 1 : 0;
}
