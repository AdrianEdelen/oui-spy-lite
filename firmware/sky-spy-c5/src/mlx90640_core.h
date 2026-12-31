#pragma once
/**
 * mlx90640_core.h - the MLX90640's arithmetic (M5Stack Unit Thermal, Seeed's Grove thermal camera:
 * 32 x 24 pixels at I2C 0x33), apart from the I2C that feeds it (grove.cpp), so it runs on a host
 * (test/host/grove_test.cpp checks it against the datasheet's worked example).
 *
 * After Melexis's datasheet (MLX90640, revision 13): the calibration is taken from the EEPROM once
 * (11.1), and each subpage's RAM turned into object temperatures (11.2). The camera measures in
 * two subpages, a chess board of pixels each (the default reading pattern); a frame is whole once
 * both have come.
 *
 * Words are as the camera sends them (big-endian on the wire, here plain uint16_t):
 *   ee     its EEPROM, 0x2400 .. 0x273F (832 words)
 *   frame  its RAM 0x0400 .. 0x073F (832 words), then control register 1 (0x800D), then the
 *          subpage the data is from (status register 0x8000, bit 0): MLX_FRAME_WORDS words
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MLX_W            32
#define MLX_H            24
#define MLX_PIX          768
#define MLX_EE_WORDS     832
#define MLX_RAM_WORDS    832
#define MLX_FRAME_WORDS  834
#define MLX_FRAME_CTRL   832     /* frame[]: the control register's copy */
#define MLX_FRAME_SUB    833     /* frame[]: the subpage */

typedef struct {
    int16_t kVdd, vdd25;
    float KvPTAT, KtPTAT, alphaPTAT;
    int16_t vPTAT25;
    int16_t gainEE;
    float tgc, KsTa;
    uint8_t resolutionEE;
    uint8_t calibrationModeEE;   /* 0x80: calibrated in the chess pattern, 0: interleaved */
    float ksTo[5];
    int16_t ct[5];               /* corner temperatures: -40, 0, CT3, CT4, 400 */
    float alphaCorr[4];          /* sensitivity correction for each range */
    float cpAlpha[2], cpKta, cpKv;
    int16_t cpOffset[2];
    float ilChessC[3];
    float kv[4];                 /* by row and column parity (2 * (row & 1) + (column & 1), 0-based) */
    float alpha[MLX_PIX];        /* sensitivity, before the CP and Ta compensation */
    float kta[MLX_PIX];
    int16_t offset[MLX_PIX];
    uint8_t bad[MLX_PIX / 8];    /* broken (EEPROM word 0) or outlier pixels: filled from their neighbours */
    uint16_t nbad;
} mlx_params_t;

/* What one subpage's frame needs for its pixels (mlx_frame_begin). */
typedef struct {
    float vdd, ta, dV, dTa;      /* dV = vdd - 3.3, dTa = ta - 25 */
    float gain, taTr, ems;
    float cp[2];                 /* the compensation pixels, per subpage */
    uint8_t sub, chess, ilc;     /* subpage; chess pattern (else interleaved); interleave/chess correction on */
} mlx_frame_t;

/* The calibration from the EEPROM: 0, or -1 when ee is no MLX90640's (an MLX90641, a blank part,
 * or nonsense: its gain, PTAT or VDD constants out of any real part's range). */
int mlx_extract(const uint16_t *ee, mlx_params_t *p);

/* A subpage's frame-wide values; emissivity ems, and tr_shift: the reflected temperature is taken
 * as ta + tr_shift (Melexis: -8 in open air, the camera's own heat). 0, or -1 when the frame is
 * not plausible (a missing word, a zero gain, a temperature no sensor reaches). */
int mlx_frame_begin(const uint16_t *frame, const mlx_params_t *p, float ems, float tr_shift, mlx_frame_t *f);

/* Object temperatures (C) of the pixels in [from, to) that this subpage measured, into to_c[];
 * the other subpage's pixels are left as they are. A pixel with no sensible value gets NaN. */
void mlx_frame_pixels(const uint16_t *frame, const mlx_params_t *p, const mlx_frame_t *f, float *to_c, int from, int to);

/* A pixel's object temperature from its compensated IR signal: v_ir after the gain, offset,
 * emissivity and gradient steps, alpha_c the compensated sensitivity. mlx_to_basic is 11.2.2.9's
 * first pass (the datasheet's example prints it); mlx_to_from adds 11.2.2.9.1's second pass with
 * the range's own slope, as Melexis's library does for every pixel. Split out so the test can feed
 * the datasheet's own numbers in. */
float mlx_to_basic(const mlx_params_t *p, float v_ir, float alpha_c, float taTr);
float mlx_to_from(const mlx_params_t *p, float v_ir, float alpha_c, float taTr);

/* The broken and outlier pixels, and any that came out NaN, from their good neighbours. */
void mlx_fill_bad(const mlx_params_t *p, float *to_c);

#ifdef __cplusplus
}
#endif
