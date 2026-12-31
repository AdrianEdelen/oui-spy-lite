/* clip_jpg.h - the boot clip's frames, decoded: what tools/make_boot_art.py writes (baseline JPEG, 8 bits, 4:2:0, the
 * whole picture in one scan, no restarts) and nothing else, straight into the panel's pixels (RGB565, the high byte
 * first). The S3's ROM has a decoder too, TJpgDec, which takes some 50 ms for one of them: too long for the clip's 30 a
 * second, let alone with Bluetooth starting on the same core (recon_shell's boot_art.cpp).
 * Its sums are done eight at a time by the S3's vector instructions (s3_vec.h), which the host does in C, so that its
 * test (test/host/boot_art_test.cpp, against a slow, exact one) checks the very same steps. No state of its own.
 * A library of its own for its flags: built for speed, and without the workaround for the first ESP32's PSRAM that the
 * rest is built with (the S3 needs none), which makes it wait for the memory after every write. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define CLIP_JPG_LOOK 9                     /* bits looked up at once */

/* Its work area: internal RAM, or it waits for PSRAM at every step; at a multiple of 16. */
typedef struct {
    int16_t d[64], t[48];                   /* a block's numbers on their way to pixels; what is put by meanwhile */
    int16_t y[4][64], c[2][64];             /* 16 x 16 pixels: light, and the two colours, a quarter of them */
    uint16_t look[4][1 << CLIP_JPG_LOOK];   /* DC 0, DC 1, AC 0, AC 1: what starts with these bits, symbol << 4 | its length; 0: a longer code */
    int16_t quick[2][1 << CLIP_JPG_LOOK];   /* AC: where the number after the code is among those bits too: number << 8 | zeros before it << 4 | bits; 0: not */
    uint8_t sym[4][256];                    /* the symbols, in their codes' order */
    uint32_t past[4][18];                   /* of each length: one past its last code, from bit 15 down */
    int32_t at[4][17];                      /* ... what its codes are short of their place in sym */
    int32_t q[2][64];                       /* the quantizers, in zigzag order as they come, and what the cosines want */
} __attribute__((aligned(16))) clip_jpg_t;

/* The JPEG of n bytes into out, at a multiple of 16, w x h (w a multiple of 16, h even). false: not whole, or not one
 * of these. */
bool clip_jpg(clip_jpg_t *j, const uint8_t *jpg, uint32_t n, uint16_t *out, int w, int h);

#ifndef __XTENSA__
long clip_jpg_wrong(void);                  /* the host's: numbers that outgrew their 16 bits, addresses that were none of 16's */
#endif
#ifdef __cplusplus
}
#endif
