#pragma once
/**
 * asr_core.h - M5Stack's ASR unit (offline voice commands, a CI-03T) on the Recon's Grove port's serial
 * side (the C5's sky-spy-c5/src/grove.cpp hears it through grove_uart.cpp). In plain C so the host tests
 * drive it (test/host/grove_bus_test.cpp).
 *
 * It talks 115200 baud 8N1. Each time it hears its wake word or one of its commands it sends five bytes
 * (M5Stack's ASR unit command table, its factory firmware):
 *    0xAA 0x55 <command number> 0x55 0xAA
 * and says something back through its own speaker. Its numbers and words are asr_word's table. Its 5 V
 * pin takes the port's red wire (3.3 V on the Recon): if it does not answer, power it on its own.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint8_t n;          /* bytes of a frame so far */
    uint8_t id;         /* its command number, the third byte */
    uint32_t good, bad; /* frames whole; frames broken off */
} asr_rx_t;

static inline void asr_init(asr_rx_t *r) { memset(r, 0, sizeof *r); }

/* One byte heard: 1 with a frame whole (its number in *id), else 0. */
static inline int asr_byte(asr_rx_t *r, uint8_t c, uint8_t *id)
{
    static const uint8_t k_frame[5] = { 0xAA, 0x55, 0, 0x55, 0xAA };
    if (r->n == 2) {
        r->id = c;
        r->n = 3;
        return 0;
    }
    if (c == k_frame[r->n]) {
        if (++r->n < 5) return 0;
        r->n = 0;
        r->good++;
        *id = r->id;
        return 1;
    }
    if (r->n) r->bad++;
    r->n = c == 0xAA ? 1 : 0;
    return 0;
}

/* What command number id means, in words; NULL for one not in its table. */
static inline const char *asr_word(uint8_t id)
{
    static const struct { uint8_t id; const char *w; } k[] = {
        { 0xFF, "hi, M five" },          { 0x01, "up" },                  { 0x02, "down" },
        { 0x03, "left" },                { 0x04, "turn left" },           { 0x05, "right" },
        { 0x06, "turn right" },          { 0x07, "forward" },             { 0x08, "front" },
        { 0x09, "backward" },            { 0x0A, "back" },                { 0x10, "open" },
        { 0x11, "close" },               { 0x12, "start" },               { 0x13, "stop" },
        { 0x14, "turn on" },             { 0x15, "turn off" },            { 0x16, "play" },
        { 0x17, "pause" },               { 0x18, "turn on the lights" },  { 0x19, "turn off the lights" },
        { 0x1A, "previous" },            { 0x1B, "next" },                { 0x20, "zero" },
        { 0x21, "one" },                 { 0x22, "two" },                 { 0x23, "three" },
        { 0x24, "four" },                { 0x25, "five" },                { 0x26, "six" },
        { 0x27, "seven" },               { 0x28, "eight" },               { 0x29, "nine" },
        { 0x30, "ok" },                  { 0x31, "hi, A S R" },           { 0x32, "hello" },
        { 0x40, "increase volume" },     { 0x41, "decrease volume" },     { 0x42, "maximum volume" },
        { 0x43, "medium volume" },       { 0x44, "minimum volume" },      { 0x45, "check firmware version" },
        { 0xFE, "hi, I am ASR" },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
        if (k[i].id == id) return k[i].w;
    return NULL;
}

/* A frame for the tests. */
static inline void asr_frame(uint8_t id, uint8_t out[5])
{
    out[0] = 0xAA; out[1] = 0x55; out[2] = id; out[3] = 0x55; out[4] = 0xAA;
}
