/**
 * mlx90640_core.c - the MLX90640's arithmetic. See mlx90640_core.h.
 *
 * Section numbers are the datasheet's (revision 13). ee[] and frame[] are indexed from their first
 * word: ee[0x10] is EEPROM 0x2410, frame[0x300] is RAM 0x0700. Pixel p (0 .. 767) is row p / 32,
 * column p % 32, both from 0; the datasheet counts both from 1 (its pixel (12, 16) is p = 367).
 * Floats throughout: the C5 has no FPU, and the datasheet's arithmetic needs nothing wider.
 */
#include "mlx90640_core.h"

#include <math.h>
#include <string.h>

/* An n-bit two's-complement field. */
static int sbits(unsigned v, int n)
{
    v &= (1u << n) - 1u;
    return v >= (1u << (n - 1)) ? (int)v - (1 << n) : (int)v;
}

static int s16(uint16_t v) { return (int16_t)v; }

/* Nibble k (1 = the lowest) of a word, as the datasheet names them. */
static unsigned nib(uint16_t w, int k) { return (w >> (4 * (k - 1))) & 0xFu; }

int mlx_extract(const uint16_t *ee, mlx_params_t *p)
{
    memset(p, 0, sizeof *p);
    if (ee[0x0A] & 0x0040) return -1;                    /* an MLX90641 sets it (Melexis: CheckEEPROMValid) */

    /* 11.1.1 VDD */
    p->kVdd = (int16_t)(sbits(ee[0x33] >> 8, 8) * 32);
    p->vdd25 = (int16_t)(((int)(ee[0x33] & 0xFF) - 256) * 32 - 8192);
    /* 11.1.2 Ta */
    p->KvPTAT = sbits(ee[0x32] >> 10, 6) / 4096.0f;
    p->KtPTAT = sbits(ee[0x32], 10) / 8.0f;
    p->vPTAT25 = (int16_t)ee[0x31];
    p->alphaPTAT = (float)(ee[0x10] >> 12) / 4.0f + 8.0f;
    /* 11.1.6 gain */
    p->gainEE = (int16_t)ee[0x30];
    /* 11.1.7 TGC, 11.1.9 KsTa, resolution */
    p->tgc = sbits(ee[0x3C], 8) / 32.0f;
    p->KsTa = sbits(ee[0x3C] >> 8, 8) / 8192.0f;
    p->resolutionEE = (uint8_t)((ee[0x38] >> 12) & 3);
    /* 11.1.10 KsTo and the corner temperatures */
    int step = (int)((ee[0x3F] >> 12) & 3) * 10;
    p->ct[0] = -40;
    p->ct[1] = 0;
    p->ct[2] = (int16_t)(nib(ee[0x3F], 2) * step);
    p->ct[3] = (int16_t)(p->ct[2] + nib(ee[0x3F], 3) * step);
    p->ct[4] = 400;
    int ksToScale = (int)nib(ee[0x3F], 1) + 8;
    p->ksTo[0] = ldexpf((float)sbits(ee[0x3D], 8), -ksToScale);
    p->ksTo[1] = ldexpf((float)sbits(ee[0x3D] >> 8, 8), -ksToScale);
    p->ksTo[2] = ldexpf((float)sbits(ee[0x3E], 8), -ksToScale);
    p->ksTo[3] = ldexpf((float)sbits(ee[0x3E] >> 8, 8), -ksToScale);
    p->ksTo[4] = -0.0002f;
    p->alphaCorr[0] = 1.0f / (1.0f + p->ksTo[0] * 40.0f);
    p->alphaCorr[1] = 1.0f;
    p->alphaCorr[2] = 1.0f + p->ksTo[1] * p->ct[2];
    p->alphaCorr[3] = p->alphaCorr[2] * (1.0f + p->ksTo[2] * (p->ct[3] - p->ct[2]));
    /* 11.1.11 the compensation pixels */
    int ktaScale1 = (int)nib(ee[0x38], 2) + 8, ktaScale2 = (int)nib(ee[0x38], 1), kvScale = (int)nib(ee[0x38], 3);
    int alphaScaleCP = (int)nib(ee[0x20], 4) + 27;
    p->cpAlpha[0] = ldexpf((float)sbits(ee[0x39], 10), -alphaScaleCP);
    p->cpAlpha[1] = p->cpAlpha[0] * (1.0f + sbits(ee[0x39] >> 10, 6) / 128.0f);
    p->cpOffset[0] = (int16_t)sbits(ee[0x3A], 10);
    p->cpOffset[1] = (int16_t)(p->cpOffset[0] + sbits(ee[0x3A] >> 10, 6));
    p->cpKta = ldexpf((float)sbits(ee[0x3B], 8), -ktaScale1);
    p->cpKv = ldexpf((float)sbits(ee[0x3B] >> 8, 8), -kvScale);
    /* 11.1.12 the interleaved / chess correction, and the pattern the part was calibrated in */
    p->calibrationModeEE = (uint8_t)(((ee[0x0A] & 0x0800) >> 4) ^ 0x80);
    p->ilChessC[0] = sbits(ee[0x35], 6) / 16.0f;
    p->ilChessC[1] = sbits(ee[0x35] >> 6, 5) / 2.0f;
    p->ilChessC[2] = sbits(ee[0x35] >> 11, 5) / 8.0f;
    /* 11.1.5 Kv: one value for each row and column parity (0-based: row 0 is the datasheet's row 1, "odd") */
    p->kv[0] = ldexpf((float)sbits(nib(ee[0x34], 4), 4), -kvScale);   /* row odd, column odd (datasheet's count) */
    p->kv[1] = ldexpf((float)sbits(nib(ee[0x34], 2), 4), -kvScale);   /* row odd, column even */
    p->kv[2] = ldexpf((float)sbits(nib(ee[0x34], 3), 4), -kvScale);   /* row even, column odd */
    p->kv[3] = ldexpf((float)sbits(nib(ee[0x34], 1), 4), -kvScale);   /* row even, column even */
    int ktaRC[4] = {
        sbits(ee[0x36] >> 8, 8),   /* row odd, column odd */
        sbits(ee[0x37] >> 8, 8),   /* row odd, column even */
        sbits(ee[0x36], 8),        /* row even, column odd */
        sbits(ee[0x37], 8),        /* row even, column even */
    };
    /* 11.1.3 offsets, 11.1.4 sensitivities (alpha), 11.1.5 Kta, per pixel */
    int occRem = (int)nib(ee[0x10], 1), occCol = (int)nib(ee[0x10], 2), occRow = (int)nib(ee[0x10], 3);
    int offRef = s16(ee[0x11]);
    int accRem = (int)nib(ee[0x20], 1), accCol = (int)nib(ee[0x20], 2), accRow = (int)nib(ee[0x20], 3);
    int alphaScale = (int)nib(ee[0x20], 4) + 30;
    int alphaRef = ee[0x21];
    for (int pix = 0; pix < MLX_PIX; pix++) {
        int i = pix / 32, j = pix % 32;
        uint16_t w = ee[0x40 + pix];
        int oRow = sbits(nib(ee[0x12 + i / 4], i % 4 + 1), 4), oCol = sbits(nib(ee[0x18 + j / 4], j % 4 + 1), 4);
        int aRow = sbits(nib(ee[0x22 + i / 4], i % 4 + 1), 4), aCol = sbits(nib(ee[0x28 + j / 4], j % 4 + 1), 4);
        p->offset[pix] = (int16_t)(offRef + oRow * (1 << occRow) + oCol * (1 << occCol) + sbits(w >> 10, 6) * (1 << occRem));
        p->alpha[pix] = ldexpf((float)(alphaRef + aRow * (1 << accRow) + aCol * (1 << accCol) + sbits(w >> 4, 6) * (1 << accRem)),
                               -alphaScale);
        int split = 2 * (i & 1) + (j & 1);
        p->kta[pix] = ldexpf((float)(ktaRC[split] + sbits(w >> 1, 3) * (1 << ktaScale2)), -ktaScale1);
        if (w == 0 || (w & 1)) {                         /* broken (all zero) or flagged an outlier */
            p->bad[pix / 8] |= (uint8_t)(1u << (pix % 8));
            p->nbad++;
        }
    }
    /* nonsense (no part has these): nothing at the address is an MLX90640, or its EEPROM read wrong */
    if (p->gainEE <= 0 || p->kVdd >= 0 || p->KtPTAT <= 0 || p->vPTAT25 <= 0 || p->nbad > 32) return -1;
    return 0;
}

int mlx_frame_begin(const uint16_t *frame, const mlx_params_t *p, float ems, float tr_shift, mlx_frame_t *f)
{
    memset(f, 0, sizeof *f);
    uint16_t ctrl = frame[MLX_FRAME_CTRL];
    if (frame[0x300] == 0x7FFF || frame[0x320] == 0x7FFF || frame[0x30A] == 0x7FFF || frame[0x32A] == 0x7FFF || !s16(frame[0x30A]))
        return -1;                                      /* Vbe, PTAT, gain, VDD: words a frame always has */
    /* 11.2.2.1 the resolution the part was calibrated at, against the one it runs at: VDD alone */
    float resCorr = ldexpf(1.0f, (int)p->resolutionEE - (int)((ctrl >> 10) & 3));
    /* 11.2.2.2 VDD */
    f->vdd = (resCorr * s16(frame[0x32A]) - p->vdd25) / (float)p->kVdd + 3.3f;
    f->dV = f->vdd - 3.3f;
    /* 11.2.2.3 Ta */
    float ptat = (float)s16(frame[0x320]), vbe = (float)s16(frame[0x300]);
    float art = ptat / (ptat * p->alphaPTAT + vbe) * 262144.0f;
    f->ta = (art / (1.0f + p->KvPTAT * f->dV) - p->vPTAT25) / p->KtPTAT + 25.0f;
    f->dTa = f->ta - 25.0f;
    if (!(f->vdd > 2.5f && f->vdd < 4.0f) || !(f->ta > -45.0f && f->ta < 130.0f)) return -1;
    /* 11.2.2.4 gain, the same for every pixel of this frame */
    f->gain = (float)p->gainEE / (float)s16(frame[0x30A]);
    /* 11.2.2.6 the compensation pixels */
    f->sub = (uint8_t)(frame[MLX_FRAME_SUB] & 1);
    f->chess = (ctrl & 0x1000) ? 1 : 0;
    f->ilc = (uint8_t)((f->chess ? 0x80 : 0) != p->calibrationModeEE);
    float k = (1.0f + p->cpKta * f->dTa) * (1.0f + p->cpKv * f->dV);
    f->cp[0] = s16(frame[0x308]) * f->gain - p->cpOffset[0] * k;
    f->cp[1] = s16(frame[0x328]) * f->gain - (p->cpOffset[1] + (f->ilc ? p->ilChessC[0] : 0.0f)) * k;
    /* 11.2.2.9 the reflected temperature's share */
    f->ems = ems > 0.0f && ems <= 1.0f ? ems : 1.0f;
    float ta4 = f->ta + 273.15f, tr4 = f->ta + tr_shift + 273.15f;
    ta4 *= ta4;
    ta4 *= ta4;
    tr4 *= tr4;
    tr4 *= tr4;
    f->taTr = tr4 - (tr4 - ta4) / f->ems;
    return 0;
}

float mlx_to_basic(const mlx_params_t *p, float v_ir, float a, float taTr)
{
    float a3 = a * a * a;
    float sx = p->ksTo[1] * sqrtf(sqrtf(a3 * v_ir + a3 * a * taTr));
    return sqrtf(sqrtf(v_ir / (a * (1.0f - p->ksTo[1] * 273.15f) + sx) + taTr)) - 273.15f;
}

float mlx_to_from(const mlx_params_t *p, float v_ir, float a, float taTr)
{
    float to = mlx_to_basic(p, v_ir, a, taTr);
    /* 11.2.2.9.1: once more with the range's own slope and corner, the basic range's too */
    int r = to < p->ct[1] ? 0 : to < p->ct[2] ? 1 : to < p->ct[3] ? 2 : 3;
    return sqrtf(sqrtf(v_ir / (a * p->alphaCorr[r] * (1.0f + p->ksTo[r] * (to - p->ct[r]))) + taTr)) - 273.15f;
}

void mlx_frame_pixels(const uint16_t *frame, const mlx_params_t *p, const mlx_frame_t *f, float *to_c, int from, int to)
{
    if (from < 0) from = 0;
    if (to > MLX_PIX) to = MLX_PIX;
    float aComp = 1.0f + p->KsTa * f->dTa;
    for (int pix = from; pix < to; pix++) {
        int il = (pix / 32) & 1;                        /* 11.2.2.7: the pixel's subpage */
        int pattern = f->chess ? il ^ (pix & 1) : il;
        if (pattern != f->sub) continue;
        uint16_t raw = frame[pix];
        if (raw == 0x7FFF) {
            to_c[pix] = NAN;
            continue;
        }
        /* 11.2.2.5 gain, then offset, Ta and VDD */
        float ir = s16(raw) * f->gain;
        ir -= p->offset[pix] * (1.0f + p->kta[pix] * f->dTa) * (1.0f + p->kv[2 * il + (pix & 1)] * f->dV);
        if (f->ilc) {                                   /* 11.1.12: measured in the pattern it was not calibrated in */
            int conv = ((pix + 2) / 4 - (pix + 3) / 4 + (pix + 1) / 4 - pix / 4) * (1 - 2 * il);
            ir += p->ilChessC[2] * (2 * il - 1) - p->ilChessC[1] * conv;
        }
        /* 11.2.2.5.4 emissivity, 11.2.2.7 gradient (the compensation pixel of the same subpage) */
        ir = ir / f->ems - p->tgc * f->cp[f->sub];
        /* 11.2.2.8 sensitivity */
        float a = (p->alpha[pix] - p->tgc * p->cpAlpha[f->sub]) * aComp;
        float t = a > 0.0f ? mlx_to_from(p, ir, a, f->taTr) : NAN;
        to_c[pix] = (t > -60.0f && t < 500.0f) ? t : NAN;
    }
}

static int is_bad(const mlx_params_t *p, const float *to_c, int pix)
{
    return (p->bad[pix / 8] >> (pix % 8) & 1) || to_c[pix] != to_c[pix];
}

void mlx_fill_bad(const mlx_params_t *p, float *to_c)
{
    for (int pix = 0; pix < MLX_PIX; pix++) {
        if (!is_bad(p, to_c, pix)) continue;
        int x = pix % 32, y = pix / 32;
        float sum = 0;
        int n = 0;
        static const int8_t d[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
        for (int k = 0; k < 4; k++) {
            int nx = x + d[k][0], ny = y + d[k][1];
            if (nx < 0 || nx >= MLX_W || ny < 0 || ny >= MLX_H) continue;
            int q = ny * 32 + nx;
            if (is_bad(p, to_c, q)) continue;
            sum += to_c[q];
            n++;
        }
        to_c[pix] = n ? sum / n : NAN;
    }
}
