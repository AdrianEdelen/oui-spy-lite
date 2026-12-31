/* sd_wake_core.h - the first words to a microSD card, before its driver's (map_tiles.cpp, sdWake; tested on the host,
 * test/host/sd_wake_test.cpp).
 *
 * The card keeps its power through a restart, and with it what it was at: cut off in the middle of a block that it
 * was sending, it answers the driver's commands with the rest of that block, and the driver takes it for no card
 * (ESP_ERR_INVALID_RESPONSE); left waiting for a block it was to be given, it answers nothing. After a power-up it is in
 * its other mode (SD, not SPI), where it heeds no CS, so that all the panel is sent on the bus they share reads as
 * commands to it.
 * So it is told to start over, CMD0 with its CS low, until it says it has (01: idle, in SPI mode). After each time it does
 * not, what ends a run of blocks that it sends (CMD12) and one that it is given (FD, which is no block's first byte), and
 * the clocks of a whole block, which bring it to the end of the one it was at. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SD_WAKE_TRIES 10                /* with something there */
#define SD_WAKE_NONE  3                 /* ... with nothing ever heard: no card */
#define SD_WAKE_N     16                /* bytes at a time (whole words, as the S3's DMA wants them) */
#define SD_WAKE_BLOCK 544               /* a block's 512 bytes, what comes before and after it, and a few */

struct SdWake {
    int tries;                          /* CMD0s sent */
    uint8_t first;                      /* what the first was answered; FF: nothing */
    bool heard;                         /* something other than silence */
};

/* Io: cs(true): its CS low; bytes(b): SD_WAKE_N bytes out of b, what came back meanwhile into it, at 400 kHz at most.
 * true: the card is idle, in SPI mode. false: none, or one that does not come round. */
template <class Io> bool sd_wake(Io &io, SdWake *w)
{
    alignas(4) uint8_t b[SD_WAKE_N];
    auto send = [&](uint8_t c, uint8_t end) {               /* that and, as a command, four zeros and its check; then nothing but clocks */
        memset(b, 0xff, sizeof b);
        b[0] = c;
        if (end) memset(b + 1, 0, 4), b[5] = end;
        io.bytes(b);
        for (size_t i = end ? 6 : 0; i < sizeof b; ++i) w->heard |= b[i] != 0xff;
    };
    *w = { 0, 0xff, false };
    bool idle = false;
    for (;;) {
        io.cs(false);
        send(0xff, 0);                                      /* (a card just powered up wants 74 clocks, its CS high) */
        io.cs(true);
        send(0x40, 0x95);                                   /* CMD0 */
        size_t at = 6;                                      /* its answer: the first byte with the top bit clear */
        while (at < sizeof b && b[at] & 0x80) ++at;
        const uint8_t r = at < sizeof b ? b[at] : 0xff;
        if (!w->tries++) w->first = r;
        idle = r == 0x01;
        while (++at < sizeof b) idle &= b[at] == 0xff;      /* (and no more than that: a block can be full of 01 as well) */
        if (idle || w->tries >= (w->heard ? SD_WAKE_TRIES : SD_WAKE_NONE)) break;
        send(0x4c, 0x61);                                   /* CMD12 */
        for (int n = 0; n < SD_WAKE_BLOCK; n += SD_WAKE_N) send(n ? 0xff : 0xfd, 0);
    }
    io.cs(false);
    send(0xff, 0);                                          /* (it lets go of its line on a clock after its CS) */
    return idle;
}

/* What the driver asks with, as a card in SPI mode has it. ACMD41 ("get ready") has one bit there, that the host knows
 * cards over 2 GB (HCS); the others are reserved and have to be 0. IDF 4.4 sends the voltages along all the same, which
 * are the SD bus's (IDF 6 leaves them out). Most cards do not mind. A Phison one ("SD128", 128 GB) says 01 to that for
 * ever, which came out as NO CARD; asked like this it is ready in 16 ms. */
#define SD_WAKE_ACMD41 41
#define SD_WAKE_HCS    0x40000000u
static inline uint32_t sd_spi_arg(uint32_t opcode, uint32_t arg)
{
    return opcode == SD_WAKE_ACMD41 ? arg & SD_WAKE_HCS : arg;
}
