// grove_test - the Grove port's thermal cameras and the units added with them, on a host.
//
// Part 1, the MLX90640's arithmetic (sky-spy-c5/src/mlx90640_core.c) against the worked example in
// Melexis's datasheet (MLX90640 revision 13, 11.2): its EEPROM words decode to every value the
// datasheet prints (VDD and PTAT constants, offsets, Kta, Kv, alpha, CP, TGC, KsTa, KsTo, the corner
// temperatures, the interleave/chess constants), its RAM words to its VDD, Ta, gain and compensation
// pixel, and its pixel (12, 16) to 80.363 C from the IR signal and sensitivity it prints.
// The example is not consistent with itself in one step: its subpage 1 compensation pixel is printed
// as 21.63 where its own formula gives 25.78, and its sensitivity takes subpage 0's CP alpha while
// its IR signal takes subpage 1's. So the whole pipeline is checked against the datasheet's formulas
// worked here in double precision from its printed inputs, for the subpage each pattern puts the
// pixel in: interleaved (the example's control register 0x0901) and chess (the camera's default),
// where subpage 0's sensitivity is exactly the printed one.
// Then: an MLX90641's EEPROM, a blank one and nonsense refused; a frame missing a word refused; the
// other subpage's pixels left alone; a broken pixel and a 0x7FFF pixel filled from their neighbours;
// a warmer pixel reading warmer; the extended ranges continuous at their corners.
//
// Part 2, the frame on its way to the phone (lib/recon_shell/src/thermal_img.h): bytes from coldest
// to hottest, the centre, NaN pixels; pieces that each fit a link packet and put back together
// exactly, through the real link framing; a lost piece losing only its frame; strays and repeats;
// the app's SENSOR line, read back as JSON by Python with its picture decoded, at every buffer size
// without a byte past the end.
//
// Part 3, the Recon's screen (thermal_img.h's span, temp_unit.h): the colours' span takes a first
// frame as it is, goes out half way at once to a hotter hottest, comes back in a tenth of the way a
// frame (four fifths back after a second of frames), never narrower than 2 C, so a scene of one temperature
// does not show its noise in every colour; a frame's bytes mapped into it and clamped at its ends;
// temperatures in Fahrenheit and Celsius as the screen writes them.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "link_proto.h"
#include "mlx90640_core.h"
#include "temp_unit.h"
#include "thermal_img.h"
#include "thermal_m5_maps.h"
#include "thermal_opts.h"

static int g_fail, g_checks;

#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static bool near_abs(double a, double b, double tol) { return fabs(a - b) <= tol; }
static bool near_rel(double a, double b, double rel) { return fabs(a - b) <= rel * fabs(b); }

// ------------------------------------------------------------------ the datasheet's example

// Table 12, the example's calibration data: EEPROM 0x2410 .. 0x243F.
static const uint16_t k_ee_example[48] = {
    0x4210, 0xFFBB, 0x0202, 0xF202, 0xF2F2, 0xE2E2, 0xD1E1, 0xB1D1,   // 0x2410
    0xF10F, 0xF00F, 0xE0EF, 0xE0EF, 0xE1E1, 0xF3F2, 0xF404, 0xE504,   // 0x2418
    0x79A6, 0x2F44, 0xFFDD, 0x2210, 0x3333, 0x2233, 0xEF01, 0x9ACC,   // 0x2420
    0xEEDC, 0x10FF, 0x2221, 0x3333, 0x2333, 0x0112, 0xEEFF, 0xBBDD,   // 0x2428
    0x18EF, 0x2FF1, 0x5952, 0x9D68, 0x5454, 0x0994, 0x6956, 0x5354,   // 0x2430
    0x2363, 0xE446, 0xFBB5, 0x044B, 0xF020, 0x9797, 0x9797, 0x2889,   // 0x2438
};
static const int k_pix = 367;   // the datasheet's pixel (12, 16): RAM 0x056F, EEPROM 0x25AF

// The example's EEPROM; every pixel has the example pixel's word (0x08A0: offset 2, alpha 10, Kta 0,
// not an outlier). calIL: the part calibrated in the interleaved pattern (0x240A bit 11).
static void example_ee(uint16_t *ee, bool calIL)
{
    for (int i = 0; i < MLX_EE_WORDS; i++) ee[i] = 0;
    for (int i = 0; i < 48; i++) ee[0x10 + i] = k_ee_example[i];
    for (int p = 0; p < MLX_PIX; p++) ee[0x40 + p] = 0x08A0;
    ee[0x0A] = calIL ? 0x0800 : 0x0000;
}

// Table 11, the example's measurement data.
static void example_frame(uint16_t *f, uint16_t ctrl, int sub)
{
    for (int i = 0; i < MLX_FRAME_WORDS; i++) f[i] = 0x0261;
    for (int i = 0x300; i < MLX_RAM_WORDS; i++) f[i] = 0;
    f[0x300] = 0x4BF2;   // Vbe
    f[0x308] = 0xFFCA;   // CP, subpage 0
    f[0x328] = 0xFFC8;   // CP, subpage 1
    f[0x30A] = 0x1881;   // gain
    f[0x320] = 0x06AF;   // PTAT
    f[0x32A] = 0xCCC5;   // VDD
    f[MLX_FRAME_CTRL] = ctrl;
    f[MLX_FRAME_SUB] = (uint16_t)sub;
}

// The datasheet's printed values, used as given.
static const double D_VDD = 3.318623737;        // 11.2.2.2: 3.3 + 0.018623737
static const double D_TA = 39.18440152;         // 11.2.2.3: 14.18440152 + 25
static const double D_GAIN = 1.01753546947234;
static const double D_PIX_OS = 700.882495690877;   // 11.2.2.5.3, pixel (12, 16)
static const double D_CP0 = 25.6666575059956;      // 11.2.2.6.2
static const double D_ALPHA = 1.26223312690854E-07;
static const double D_ACP0 = 4.07453626394272E-09, D_ACP1 = 3.85171006200835E-09;
static const double D_KSTA = -0.001953125, D_KSTO = -0.00080108642578125;
static const double D_VIR = 679.250909123826, D_ACOMP = 1.1876487360496E-07, D_TATR = 9516495632.56, D_TO = 80.363312506592;

// 11.2.2.9 and 11.2.2.9.1 in double, from the example's numbers (corner temperatures -40, 0, 160, 320).
static double ds_to(double vir, double a, double taTr, bool extended)
{
    double sx = D_KSTO * sqrt(sqrt(a * a * a * vir + a * a * a * a * taTr));
    double to = sqrt(sqrt(vir / (a * (1 - D_KSTO * 273.15) + sx) + taTr)) - 273.15;
    if (!extended) return to;
    static const double ct[4] = { -40, 0, 160, 320 };
    double corr[4] = { 1 / (1 + D_KSTO * 40), 1, 1 + D_KSTO * 160, (1 + D_KSTO * 160) * (1 + D_KSTO * 160) };
    int r = to < 0 ? 0 : to < 160 ? 1 : to < 320 ? 2 : 3;
    return sqrt(sqrt(vir / (a * corr[r] * (1 + D_KSTO * (to - ct[r]))) + taTr)) - 273.15;
}

static void test_extract(void)
{
    static uint16_t ee[MLX_EE_WORDS];
    static mlx_params_t p;
    example_ee(ee, false);
    CHECK(mlx_extract(ee, &p) == 0, "the example's EEPROM is an MLX90640's");
    CHECK(p.kVdd == -3168 && p.vdd25 == -13056, "kVdd %d vdd25 %d", p.kVdd, p.vdd25);
    CHECK(near_rel(p.KvPTAT, 0.005371094, 1e-6) && p.KtPTAT == 42.25f && p.vPTAT25 == 12273 && p.alphaPTAT == 9.0f,
          "PTAT %g %g %d %g", p.KvPTAT, p.KtPTAT, p.vPTAT25, p.alphaPTAT);
    CHECK(p.gainEE == 6383, "gain %d", p.gainEE);
    CHECK(p.tgc == 1.0f && near_rel(p.KsTa, D_KSTA, 1e-7), "tgc %g KsTa %g", p.tgc, p.KsTa);
    CHECK(p.resolutionEE == 2, "resolution %d", p.resolutionEE);
    CHECK(p.ct[0] == -40 && p.ct[1] == 0 && p.ct[2] == 160 && p.ct[3] == 320, "CT %d %d %d %d", p.ct[0], p.ct[1], p.ct[2], p.ct[3]);
    for (int i = 0; i < 4; i++) CHECK(near_rel(p.ksTo[i], D_KSTO, 1e-6), "KsTo%d %g", i + 1, p.ksTo[i]);
    CHECK(near_rel(p.alphaCorr[0], 1.033104231, 1e-6) && p.alphaCorr[1] == 1.0f && near_rel(p.alphaCorr[2], 0.871826172, 1e-6) &&
              near_rel(p.alphaCorr[3], 0.76008087418, 1e-6),
          "alpha corrections %g %g %g %g", p.alphaCorr[0], p.alphaCorr[1], p.alphaCorr[2], p.alphaCorr[3]);
    CHECK(p.cpOffset[0] == -75 && p.cpOffset[1] == -77, "CP offsets %d %d", p.cpOffset[0], p.cpOffset[1]);
    CHECK(near_rel(p.cpAlpha[0], D_ACP0, 1e-6) && near_rel(p.cpAlpha[1], D_ACP1, 1e-6), "CP alpha %g %g", p.cpAlpha[0], p.cpAlpha[1]);
    CHECK(p.cpKta == 0.00457763671875f && p.cpKv == 0.5f, "CP Kta %g Kv %g", p.cpKta, p.cpKv);
    CHECK(p.ilChessC[0] == 1.25f && p.ilChessC[1] == 3.0f && p.ilChessC[2] == 0.125f, "IL chess %g %g %g", p.ilChessC[0], p.ilChessC[1],
          p.ilChessC[2]);
    CHECK(p.calibrationModeEE == 0x80, "calibrated in the chess pattern: %#x", p.calibrationModeEE);
    // pixel (12, 16): offset -75, Kta 0.005126953125, Kv 0.5 (row and column even, as the datasheet counts), alpha
    CHECK(p.offset[k_pix] == -75, "offset %d", p.offset[k_pix]);
    CHECK(p.kta[k_pix] == 0.005126953125f, "Kta %.12g", p.kta[k_pix]);
    CHECK(p.kv[2 * ((k_pix / 32) & 1) + (k_pix & 1)] == 0.5f, "Kv %g", p.kv[3]);
    CHECK(near_rel(p.alpha[k_pix], D_ALPHA, 1e-6), "alpha %.12g", p.alpha[k_pix]);
    // the other parities: Kv RoCo 5, ReCo 4, RoCe 5, ReCe 4 (/8); Kta RoCo 105, ReCo 86, RoCe 83, ReCe 84 (/2^14)
    CHECK(p.kv[0] == 0.625f && p.kv[1] == 0.625f && p.kv[2] == 0.5f && p.kv[3] == 0.5f, "Kv %g %g %g %g", p.kv[0], p.kv[1], p.kv[2], p.kv[3]);
    CHECK(p.kta[0] == 105 / 16384.0f && p.kta[1] == 83 / 16384.0f && p.kta[32] == 86 / 16384.0f && p.kta[33] == 84 / 16384.0f,
          "Kta by parity %g %g %g %g", p.kta[0], p.kta[1], p.kta[32], p.kta[33]);
    // pixel (1, 1): offset -69 + 2*4 + (-1)*2 + 2 = -61; alpha (12100 + (-3)*512 + (-4)*1024 + 10*64) / 2^37.
    // (0x2428 is 0xEEDC: ACC_column_01 is its low nibble, 0xC = -4. Table 12 decodes it as -3, and its
    // other three columns one off as well; the word is what the part holds.)
    CHECK(p.offset[0] == -61, "offset (1, 1) %d", p.offset[0]);
    CHECK(near_rel(p.alpha[0], (12100 - 3 * 512 - 4 * 1024 + 640) / 137438953472.0, 1e-6), "alpha (1, 1) %g", p.alpha[0]);
    CHECK(p.nbad == 0, "no bad pixels: %d", p.nbad);
    example_ee(ee, true);
    CHECK(mlx_extract(ee, &p) == 0 && p.calibrationModeEE == 0, "calibrated interleaved: %#x", p.calibrationModeEE);

    // not an MLX90640's
    example_ee(ee, false);
    ee[0x0A] |= 0x0040;
    CHECK(mlx_extract(ee, &p) == -1, "an MLX90641's EEPROM refused");
    for (int i = 0; i < MLX_EE_WORDS; i++) ee[i] = 0xFFFF;
    CHECK(mlx_extract(ee, &p) == -1, "a blank (0xFFFF) EEPROM refused");
    for (int i = 0; i < MLX_EE_WORDS; i++) ee[i] = 0;
    CHECK(mlx_extract(ee, &p) == -1, "an EEPROM of zeros refused");
    srand(7);
    int took = 0;
    for (int k = 0; k < 200; k++) {
        for (int i = 0; i < MLX_EE_WORDS; i++) ee[i] = (uint16_t)rand();
        took += mlx_extract(ee, &p) == 0;
    }
    CHECK(took == 0, "random EEPROMs taken for an MLX90640: %d of 200", took);
    // a broken pixel and an outlier are counted
    example_ee(ee, false);
    ee[0x40 + 100] = 0;
    ee[0x40 + 200] |= 1;
    CHECK(mlx_extract(ee, &p) == 0 && p.nbad == 2 && (p.bad[100 / 8] >> (100 % 8) & 1) && (p.bad[200 / 8] >> (200 % 8) & 1),
          "bad pixels %d", p.nbad);
}

static void test_frame(void)
{
    static uint16_t ee[MLX_EE_WORDS], fr[MLX_FRAME_WORDS];
    static mlx_params_t p;
    static float t[MLX_PIX];
    mlx_frame_t f;
    // 11.2.2.9's last step, from the IR signal and sensitivity it prints
    example_ee(ee, false);
    mlx_extract(ee, &p);
    float to = mlx_to_basic(&p, (float)D_VIR, (float)D_ACOMP, (float)D_TATR);
    CHECK(near_abs(to, D_TO, 0.002), "To (12, 16) %.4f, the datasheet's 80.3633", to);
    to = mlx_to_from(&p, (float)D_VIR, (float)D_ACOMP, (float)D_TATR);
    CHECK(near_abs(to, ds_to(D_VIR, D_ACOMP, D_TATR, true), 0.005), "To (12, 16) with the range's own slope %.4f, %.4f", to,
          ds_to(D_VIR, D_ACOMP, D_TATR, true));

    // the example as printed: interleaved (0x0901), the part calibrated interleaved (no correction), pixel (12, 16) in subpage 1
    example_ee(ee, true);
    mlx_extract(ee, &p);
    example_frame(fr, 0x0901, 1);
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f) == 0, "the example's frame");
    CHECK(near_abs(f.vdd, D_VDD, 1e-5), "VDD %.7f", f.vdd);
    CHECK(near_abs(f.ta, D_TA, 1e-3), "Ta %.6f", f.ta);
    CHECK(near_rel(f.gain, D_GAIN, 1e-6), "gain %.9f", f.gain);
    CHECK(near_abs(f.cp[0], D_CP0, 1e-3), "CP subpage 0 %.6f", f.cp[0]);
    CHECK(!f.chess && f.sub == 1 && !f.ilc, "interleaved, subpage 1, no correction");
    double dTa = D_TA - 25, dV = D_VDD - 3.3, taTr = pow(D_TA + 273.15, 4);
    double cp1 = -56 * D_GAIN + 77 * (1 + 0.00457763671875 * dTa) * (1 + 0.5 * dV);
    CHECK(near_abs(f.cp[1], cp1, 1e-3), "CP subpage 1 %.6f, the formula's %.6f (the datasheet prints 21.63)", f.cp[1], cp1);
    for (int i = 0; i < MLX_PIX; i++) t[i] = -999;
    mlx_frame_pixels(fr, &p, &f, t, 0, MLX_PIX);
    double want = ds_to(D_PIX_OS - cp1, (D_ALPHA - D_ACP1) * (1 + D_KSTA * dTa), taTr, true);
    CHECK(near_abs(t[k_pix], want, 0.01), "To (12, 16) interleaved %.4f, %.4f", t[k_pix], want);
    CHECK(t[k_pix - 1] != -999 && t[k_pix - 32] == -999, "interleaved: row 12 measured in subpage 1, row 11 not");

    // the camera's default: chess (0x1901), calibrated chess; pixel (12, 16) in subpage 0, whose sensitivity the datasheet prints
    example_ee(ee, false);
    mlx_extract(ee, &p);
    example_frame(fr, 0x1901, 0);
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f) == 0 && f.chess && !f.ilc && f.sub == 0, "chess, subpage 0");
    for (int i = 0; i < MLX_PIX; i++) t[i] = -999;
    mlx_frame_pixels(fr, &p, &f, t, 0, MLX_PIX);
    double aComp = (D_ALPHA - D_ACP0) * (1 + D_KSTA * dTa);
    // (the datasheet works this step with Ta rounded to 39.184: 1.1876487e-07 against 1.1876478e-07)
    CHECK(near_rel(aComp, D_ACOMP, 1e-5), "subpage 0's sensitivity is the datasheet's %.12g", aComp);
    want = ds_to(D_PIX_OS - D_CP0, D_ACOMP, taTr, true);
    CHECK(near_abs(t[k_pix], want, 0.01), "To (12, 16) chess %.4f, %.4f", t[k_pix], want);
    int mine = 0, other = 0;
    for (int i = 0; i < MLX_PIX; i++) {
        bool sub0 = (((i / 32) & 1) ^ (i & 1)) == 0;
        if (sub0) mine += t[i] != -999;
        else other += t[i] != -999;
    }
    CHECK(mine == 384 && other == 0, "chess subpage 0: its 384 pixels, none of the others (%d, %d)", mine, other);
    // the same in slices, as the C5 does it
    static float t2[MLX_PIX];
    for (int i = 0; i < MLX_PIX; i++) t2[i] = -999;
    for (int s = 0; s < MLX_PIX; s += 192) mlx_frame_pixels(fr, &p, &f, t2, s, s + 192);
    CHECK(!memcmp(t, t2, sizeof t), "slices give the same frame");
    // emissivity 0.95: the object reads warmer for the same signal
    mlx_frame_t f95;
    mlx_frame_begin(fr, &p, 0.95f, -8.0f, &f95);
    for (int i = 0; i < MLX_PIX; i++) t2[i] = -999;
    mlx_frame_pixels(fr, &p, &f95, t2, 0, MLX_PIX);
    CHECK(t2[k_pix] > t[k_pix] + 0.5f, "emissivity 0.95 %.2f over 1.0's %.2f", t2[k_pix], t[k_pix]);
    // a warmer pixel reads warmer, and the extended ranges join without a step at their corners
    float last = -1000;
    bool mono = true;
    float jump = 0;
    for (int raw = -400; raw <= 12000; raw += 20) {
        fr[k_pix] = (uint16_t)(int16_t)raw;
        mlx_frame_pixels(fr, &p, &f, t, k_pix, k_pix + 1);
        if (t[k_pix] != t[k_pix]) continue;
        if (last > -1000 && t[k_pix] <= last) mono = false;
        if (last > -1000 && t[k_pix] - last > jump) jump = t[k_pix] - last;
        last = t[k_pix];
    }
    CHECK(mono, "To rises with the IR signal");
    CHECK(jump < 3.0f, "no jump at a corner temperature: the largest step %.2f C for 20 counts", jump);
    CHECK(last > 320, "the hottest reaches the fourth range: %.1f", last);
    fr[k_pix] = 0x0261;

    // resolution 19 bits: VDD's word is halved back, the rest unchanged
    example_frame(fr, 0x1901 | 0x0C00, 0);
    fr[0x32A] = (uint16_t)(int16_t)(-13115 * 2);
    mlx_frame_t fres;
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &fres) == 0 && near_abs(fres.vdd, D_VDD, 1e-4), "VDD at 19 bits %.6f", fres.vdd);

    // the calibrated pattern differs from the one measured: the interleave/chess correction on
    example_ee(ee, true);
    mlx_extract(ee, &p);
    example_frame(fr, 0x1901, 0);
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f) == 0 && f.ilc, "chess on a part calibrated interleaved: corrected");

    // frames refused
    example_ee(ee, false);
    mlx_extract(ee, &p);
    example_frame(fr, 0x1901, 0);
    fr[0x300] = 0x7FFF;
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f) == -1, "no Vbe: refused");
    example_frame(fr, 0x1901, 0);
    fr[0x30A] = 0;
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f) == -1, "no gain: refused");
    example_frame(fr, 0x1901, 0);
    fr[0x320] = 0x7000;
    CHECK(mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f) == -1, "a Ta no sensor reaches: refused (%.1f)", f.ta);

    // a 0x7FFF pixel and a broken one: NaN, then their neighbours' mean
    example_ee(ee, false);
    ee[0x40 + 100] = 0;
    mlx_extract(ee, &p);
    for (int sub = 0; sub < 2; sub++) {
        example_frame(fr, 0x1901, sub);
        fr[200] = 0x7FFF;
        for (int i = 0; i < MLX_PIX; i++) fr[i] = (uint16_t)(400 + i % 32 * 10);   // warmer to the right
        fr[200] = 0x7FFF;
        mlx_frame_begin(fr, &p, 1.0f, -8.0f, &f);
        mlx_frame_pixels(fr, &p, &f, t, 0, MLX_PIX);
    }
    CHECK(t[200] != t[200], "a 0x7FFF pixel is NaN");
    float l = t[199], r = t[201], u = t[168], d = t[232];
    float b0l = t[99], b0r = t[101], b0u = t[68], b0d = t[132];
    mlx_fill_bad(&p, t);
    CHECK(near_abs(t[200], (l + r + u + d) / 4, 1e-4), "filled from its four neighbours: %.3f", t[200]);
    CHECK(near_abs(t[100], (b0l + b0r + b0u + b0d) / 4, 1e-4), "the broken pixel too: %.3f", t[100]);
    int nan = 0;
    for (int i = 0; i < MLX_PIX; i++) nan += t[i] != t[i];
    CHECK(nan == 0, "no NaN left: %d", nan);
}

// ------------------------------------------------------------------ the frame on its way

static std::string g_json_lines;   // every SENSOR line JSON written, for Python to read back

static void test_pack(void)
{
    static float t[THERMAL_MAX_PX];
    static uint8_t px[THERMAL_MAX_PX], out[LINK_PAYLOAD_MAX];
    link_thermal_t h;
    memset(&h, 0, sizeof h);
    for (int i = 0; i < 768; i++) t[i] = 20.0f + (i % 32) * 0.5f + (i / 32) * 0.1f;
    t[5] = NAN;
    t[700] = 61.25f;
    thermal_quantize(t, 32, 24, &h, px);
    CHECK(h.w == 32 && h.h == 24, "size");
    CHECK(h.lo == 2000 && h.hi == 6125, "lo %d hi %d", h.lo, h.hi);
    CHECK(px[0] == 0 && px[700] == 255 && px[5] == 0, "coldest 0, hottest 255, NaN 0: %d %d %d", px[0], px[700], px[5]);
    float ctr = (t[11 * 32 + 15] + t[11 * 32 + 16] + t[12 * 32 + 15] + t[12 * 32 + 16]) / 4;
    CHECK(h.ctr == thermal_cc(ctr), "centre %d %d", h.ctr, thermal_cc(ctr));
    int ok = 1;
    for (int i = 0; i < 768; i++)
        if (i != 5 && i != 700 && abs((int)px[i] - (int)lrintf((t[i] - 20.0f) * 255 / 41.25f)) > 0) ok = 0;
    CHECK(ok, "every pixel scaled from lo to hi");
    float flat[64];
    for (int i = 0; i < 64; i++) flat[i] = 25.0f;
    uint8_t fpx[64];
    link_thermal_t fh;
    memset(&fh, 0, sizeof fh);
    thermal_quantize(flat, 8, 8, &fh, fpx);
    CHECK(fh.lo == 2500 && fh.hi == 2500 && fpx[0] == 0 && fpx[63] == 0 && fh.ctr == 2500, "a flat scene: lo = hi, all 0");
    for (int i = 0; i < 64; i++) flat[i] = NAN;
    thermal_quantize(flat, 8, 8, &fh, fpx);
    CHECK(fh.lo == INT16_MIN && fh.hi == INT16_MIN && fh.ctr == INT16_MIN, "no pixel at all: no readings");

    // pieces, through the real link framing and back
    h.addr = 0x33;
    h.chip = LINK_THERMAL_MLX90640;
    h.seq = 7;
    h.amb = 2187;
    CHECK(thermal_pieces(32, 24) == 4 && thermal_rows_per_piece(32) == 7, "32 x 24: 4 pieces of 7 rows");
    CHECK(thermal_pieces(8, 8) == 1, "8 x 8: one piece");
    static thermal_asm_t a;
    memset(&a, 0, sizeof a);
    int done = 0;
    for (int k = 0;; k++) {
        int n = thermal_piece(&h, px, k, out);
        if (!n) break;
        CHECK(n <= LINK_PAYLOAD_MAX, "piece %d fits a packet: %d", k, n);
        uint8_t pkt[LINK_PKT_MAX];
        int m = link_packet(pkt, LINK_T_LINE, LINK_LINE_THERMAL, 0, out, n);
        CHECK(m == n + LINK_OVERHEAD, "framed");
        CHECK(pkt[3] == LINK_LINE_THERMAL && pkt[5] == n, "type and length in the header");
        done += thermal_asm_put(&a, pkt + LINK_HEADER, pkt[5]) == 1;
    }
    CHECK(done == 1 && a.n == 1 && a.lost == 0, "one whole frame");
    CHECK(!memcmp(a.px, px, 768) && a.h.lo == h.lo && a.h.hi == h.hi && a.h.ctr == h.ctr && a.h.amb == 2187 && a.h.addr == 0x33 &&
              a.h.chip == LINK_THERMAL_MLX90640 && a.h.w == 32 && a.h.h == 24,
          "put back exactly");
    // a lost piece loses its frame only
    h.seq = 8;
    int got = 0;
    for (int k = 0; k < 4; k++) {
        int n = thermal_piece(&h, px, k, out);
        if (k == 2) continue;
        got += thermal_asm_put(&a, out, n) == 1;
    }
    CHECK(got == 0 && a.n == 1 && a.lost == 1, "a frame missing a piece is given up (lost %u)", a.lost);
    h.seq = 9;
    px[0] = 99;
    for (int k = 0; k < 4; k++) got += thermal_asm_put(&a, out, thermal_piece(&h, px, k, out)) == 1;
    CHECK(got == 1 && a.n == 2 && a.px[0] == 99, "the next one whole");
    // a frame joined part way through, a repeated last piece, junk
    h.seq = 10;
    got = 0;
    for (int k = 2; k < 4; k++) got += thermal_asm_put(&a, out, thermal_piece(&h, px, k, out)) == 1;
    CHECK(got == 0 && a.n == 2, "half a frame is no frame");
    h.seq = 11;
    for (int k = 0; k < 4; k++) got += thermal_asm_put(&a, out, thermal_piece(&h, px, k, out)) == 1;
    got += thermal_asm_put(&a, out, thermal_piece(&h, px, 3, out)) == 1;
    CHECK(got == 1 && a.n == 3, "a repeated last piece adds nothing");
    CHECK(thermal_asm_put(&a, out, 5) == -1, "too short");
    int n = thermal_piece(&h, px, 0, out);
    CHECK(thermal_asm_put(&a, out, n - 1) == -1, "a length that does not match its rows");
    link_thermal_t bad = h;
    bad.w = 33;
    memcpy(out, &bad, sizeof bad);
    CHECK(thermal_asm_put(&a, out, n) == -1, "too wide");
    // an 8 x 8 Grid-EYE frame in one piece
    link_thermal_t g = fh;
    g.addr = 0x68;
    g.chip = LINK_THERMAL_AMG8833;
    g.seq = 1;
    g.amb = INT16_MIN;
    for (int i = 0; i < 64; i++) flat[i] = 20 + i * 0.25f;
    thermal_quantize(flat, 8, 8, &g, fpx);
    n = thermal_piece(&g, fpx, 0, out);
    CHECK(n == (int)sizeof g + 64 && thermal_asm_put(&a, out, n) == 1 && a.h.w == 8 && !memcmp(a.px, fpx, 64), "8 x 8 whole");

    // the app's line
    static char line[THERMAL_LINE_MAX];
    int m = thermal_json(&a.h, a.px, line, sizeof line);
    CHECK(m > 0 && line[m] == 0 && (int)strlen(line) == m, "the Grid-EYE's line");
    CHECK(!strstr(line, "\"amb\""), "no surroundings: no amb");
    g_json_lines += line;
    g_json_lines += "\n";
    // the MLX90640 frame again, the longest line there is
    h.seq = 12;
    for (int k = 0; k < 4; k++) thermal_asm_put(&a, out, thermal_piece(&h, px, k, out));
    m = thermal_json(&a.h, a.px, line, sizeof line);
    CHECK(m > 1024 && m < THERMAL_LINE_MAX - 1, "the 32 x 24 line: %d", m);
    CHECK(!strstr(line, "\"h\":") && !strstr(line, "\"w\":"), "no key another unit's reading has (\"h\" is humidity)");
    g_json_lines += line;
    g_json_lines += "\n";
    std::string want(line);
    // readings only (no picture): what the card log and the screen get
    char r[200];
    m = thermal_json(&a.h, NULL, r, sizeof r);
    CHECK(m > 0 && !strstr(r, "px") && strstr(r, "\"tmin\":20.00") && strstr(r, "\"tmax\":61.25") && strstr(r, "\"amb\":21.87"), "readings: %s", r);
    g_json_lines += r;
    g_json_lines += "\n";
    // every buffer size: whole or nothing, never a byte past the end
    for (int cap = 1; cap <= (int)want.size() + 2; cap++) {
        std::vector<char> buf(cap + 16, (char)0x5A);
        int k = thermal_json(&a.h, a.px, buf.data(), cap);
        bool clean = true;
        for (int i = cap; i < cap + 16; i++) clean &= buf[i] == (char)0x5A;
        CHECK(clean, "cap %d: a byte past the end", cap);
        if (k) CHECK(k == (int)want.size() && !memcmp(buf.data(), want.c_str(), k), "cap %d: a cut line", cap);
        else CHECK(cap <= (int)want.size(), "cap %d: room enough, nothing written", cap);
    }
    // negative temperatures
    link_thermal_t neg = a.h;
    neg.lo = -405;
    neg.hi = -5;
    neg.ctr = -100;
    neg.amb = 0;
    m = thermal_json(&neg, NULL, r, sizeof r);
    CHECK(strstr(r, "\"tmax\":-0.05,\"tmin\":-4.05,\"tc\":-1.00,\"amb\":0.00"), "below zero: %s", r);
    g_json_lines += r;
    g_json_lines += "\n";
}

// The palette: its stops exact, every step in between no darker than the step before in total
// brightness; and samples the app's test checks its own palette against (grove_units_test.dart).
static void test_palette(void)
{
    for (int k = 0; k < 6; k++) {
        uint8_t r, g, b;
        thermal_color(k_thermal_stops[k][0], &r, &g, &b);
        CHECK(r == k_thermal_stops[k][1] && g == k_thermal_stops[k][2] && b == k_thermal_stops[k][3], "stop %d", k);
    }
    int last = -1;
    bool up = true;
    for (int v = 0; v < 256; v++) {
        uint8_t r, g, b;
        thermal_color((uint8_t)v, &r, &g, &b);
        int lum = r * 3 + g * 6 + b;
        if (lum + 8 < last) up = false;
        last = lum;
    }
    CHECK(up, "the palette brightens from cold to hot");
    static const int k_samples[] = { 0, 1, 37, 63, 64, 65, 100, 127, 128, 129, 150, 191, 192, 200, 231, 232, 233, 254, 255 };
    for (int v : k_samples) {
        uint8_t r, g, b;
        thermal_color((uint8_t)v, &r, &g, &b);
        printf("palette %d %d %d %d\n", v, r, g, b);
    }
}

// ------------------------------------------------------------------ the Recon's screen
static void test_span(void)
{
    thermal_span_t sp = {};
    uint8_t m[256];
    thermal_span_map(&sp, 2000, 3000, m);
    CHECK(m[0] == 0 && m[128] == 128 && m[255] == 255, "no span yet: each byte as it is");
    thermal_span_step(&sp, INT16_MIN, 3000, 0);
    CHECK(!sp.on, "a frame without temperatures leaves it");
    thermal_span_step(&sp, 2000, 3000, 0);
    CHECK(sp.on && near_abs(sp.lo, 2000, 0.01) && near_abs(sp.hi, 3000, 0.01), "the first frame: its own span (%.1f .. %.1f)",
          sp.lo, sp.hi);
    thermal_span_map(&sp, 2000, 3000, m);
    bool same = true;
    for (int v = 0; v < 256; v++) same = same && m[v] == v;
    CHECK(same, "a frame of the span's own: each byte as it is");

    // a hotter hottest (40 C in a 20 .. 30 C span): half way out at once, its own hottest at the top
    thermal_span_step(&sp, 2000, 4000, 0);
    CHECK(near_abs(sp.hi, 3500, 0.5) && near_abs(sp.lo, 2000, 0.5), "hotter: half way out at once (%.1f)", sp.hi);
    thermal_span_map(&sp, 2000, 4000, m);
    CHECK(m[0] == 0 && m[255] == 255, "past the span's top: the top (%d %d)", m[0], m[255]);
    int want = (int)lrint((2000.0 * 128 / 255.0) * 255 / 1500.0);   // 30.04 C in 20 .. 35 C
    CHECK(abs(m[128] - want) <= 1, "a byte at its place in the span: %d, %d wanted", m[128], want);
    thermal_span_step(&sp, 2000, 4000, 0);
    CHECK(near_abs(sp.hi, 3750, 0.5), "and half the rest the next frame (%.1f)", sp.hi);

    // it goes: back in a tenth of the way a frame, four fifths of the way after a second of frames
    float prev = sp.hi;
    bool slow = true;
    for (int i = 0; i < 16; i++) {
        thermal_span_step(&sp, 2000, 3000, 0);
        slow = slow && prev - sp.hi <= 0.1f * (prev - 3000) + 0.01f && sp.hi < prev;
        prev = sp.hi;
    }
    CHECK(slow, "back in a tenth of the way a frame");
    CHECK(sp.hi - 3000 < 0.2f * 750 && sp.hi > 3000, "four fifths back after a second of frames (%.1f)", sp.hi);
    thermal_span_step(&sp, 2100, 2900, 1);
    CHECK(near_abs(sp.lo, 2100, 0.01) && near_abs(sp.hi, 2900, 0.01), "snapped to a frame's own (%.1f .. %.1f)", sp.lo, sp.hi);

    // a scene of one temperature, 21 C with its noise: never under 2 C, so the noise stays a few colours
    thermal_span_t w = {};
    int widest = 0;
    float lo0 = 0, hi0 = 0;
    bool steady = true;
    for (int i = 0; i < 64; i++) {
        int16_t lo = (int16_t)(2085 + (i * 7) % 11), hi = (int16_t)(2105 + (i * 5) % 11);
        thermal_span_step(&w, lo, hi, 0);
        CHECK(w.hi - w.lo >= THERMAL_SPAN_MIN - 0.01f, "never under 2 C (%.1f)", w.hi - w.lo);
        thermal_span_map(&w, lo, hi, m);
        if (m[255] - m[0] > widest) widest = m[255] - m[0];
        if (i == 32) {
            lo0 = w.lo;
            hi0 = w.hi;
        }
        if (i > 32) steady = steady && fabsf(w.lo - lo0) < 10 && fabsf(w.hi - hi0) < 10;
    }
    CHECK(widest < 64, "its noise in a quarter of the colours at most (%d of 256)", widest);
    CHECK(steady, "the span holds still within 0.1 C");

    // F or C, as the screen writes them
    char t[16];
    temp_fmt(22.4f, false, t, sizeof t);
    CHECK(!strcmp(t, "22.4 C"), "22.4 C: %s", t);
    temp_fmt(22.4f, true, t, sizeof t);
    CHECK(!strcmp(t, "72.3 F"), "22.4 C in F: %s", t);
    temp_fmt(-40.0f, true, t, sizeof t);
    CHECK(!strcmp(t, "-40.0 F"), "-40 C in F: %s", t);
    temp_fmt(300.0f, true, t, sizeof t);
    CHECK(!strcmp(t, "572.0 F"), "the camera's hottest, 300 C, in F: %s", t);
    temp_fmt(NAN, true, t, sizeof t);
    CHECK(!strcmp(t, "--"), "none: %s", t);
    CHECK(near_abs(temp_in(100.0f, true), 212.0, 1e-4) && near_abs(temp_in(100.0f, false), 100.0, 1e-6), "100 C");
    CHECK(near_abs(temp_diff(1.0f, true), 1.8, 1e-6) && near_abs(temp_diff(1.0f, false), 1.0, 1e-6), "a degree's span");
}

// The picture the right way round: a frame with a hot pixel at the sensor's own top left (its first
// pixel as read) and a warm one at its bottom left, through each orientation, and through the S3's
// frame assembly (sensors.cpp) as the screen and the app get it. The Recon's screen turned round
// (shell_set_flipped) turns the panel itself, so a picture drawn right is right that way too.
// The thermal camera's options (thermal_opts.h): M5Stack's demo's settings and the Recon's picture as it was by
// default; a blob from an older image or a torn write kept to what the screen can use, field by field; set,
// fixed first. And M5Stack's four colour maps as its demo has them (thermal_m5_maps.h): 256 colours each,
// golden and its rainbow dark to near white, iron black white at its coldest and yellow at its hottest.
static void test_opts(void)
{
    thermal_opts_t d;
    thermal_opts_defaults(&d);
    CHECK(d.pal == TH_PAL_HEAT && d.mark == TH_MARK_ALL && !d.blocky && d.orient == THERMAL_ORIENT_DEFAULT &&
              d.area == TH_AREA_WHOLE && d.rate == 6 && d.noise == 8 && d.lights == TH_LIGHTS_CROSS && !d.hiOn && !d.loOn,
          "defaults: HEAT, all marks, smoothed, mirrored, whole, 32 a second, filter 8, lights the crosshair's, alarms off");
    thermal_opts_t o = d;
    CHECK(thermal_opts_fix(&o) && !memcmp(&o, &d, sizeof o), "the defaults need no fixing");
    o.pal = TH_PALS;
    o.mark = 9;
    o.orient = 0x07;
    o.rate = 7;                         // 64 a second: wants 800 kHz
    o.noise = 16;
    o.lights = TH_LIGHTS_N;
    o.hiAt = 31000;
    o.loOn = 1;
    o.loAt = -2000;
    CHECK(!thermal_opts_fix(&o), "a bad blob is fixed");
    CHECK(o.pal == TH_PAL_HEAT && o.mark == TH_MARK_ALL && o.orient == THERMAL_ORIENT_DEFAULT && o.rate == 6 && o.noise == 8 &&
              o.lights == TH_LIGHTS_CROSS && o.hiAt == TH_ALARM_HI_DEF && o.loOn == 1 && o.loAt == -2000,
          "each bad field to its default, the good ones kept: pal %u mark %u orient %u rate %u noise %u lights %u hi %d lo %u/%d",
          o.pal, o.mark, o.orient, o.rate, o.noise, o.lights, o.hiAt, o.loOn, o.loAt);
    {   // LIGHTS kept by the image before: its "on" (1) is the crosshair's now; HOTTEST (2) and THEME (0) kept
        thermal_opts_t l = d;
        l.lights = 1;
        bool on = thermal_opts_fix(&l) && l.lights == TH_LIGHTS_CROSS;
        l.lights = TH_LIGHTS_HOTTEST;
        bool hot = thermal_opts_fix(&l) && l.lights == TH_LIGHTS_HOTTEST;
        l.lights = TH_LIGHTS_THEME;
        bool off = thermal_opts_fix(&l) && l.lights == TH_LIGHTS_THEME;
        CHECK(on && hot && off, "LIGHTS: a kept on is CROSS, HOTTEST and THEME kept as they are");
    }
    thermal_opts_t n = *thermal_opts();
    CHECK(!memcmp(&n, &d, sizeof n), "in use before any is set: the defaults");
    n.pal = TH_PAL_IRON;
    n.orient = THERMAL_MIRROR | THERMAL_FLIP;
    n.noise = 99;
    thermal_opts_set(&n);
    CHECK(thermal_opts()->pal == TH_PAL_IRON && thermal_opts()->orient == (THERMAL_MIRROR | THERMAL_FLIP) && thermal_opts()->noise == 8,
          "set: in use at once, fixed first");
    thermal_opts_set(&d);
    // M5's maps, as its demo has them
    CHECK(k_m5_golden[0] == 0x0004 && k_m5_golden[255] == 0xFFFF && k_m5_rainbow[0] < k_m5_rainbow[200] &&
              k_m5_ironblack[0] == 0xFFFF && (k_m5_ironblack[255] >> 11) == 31 && (k_m5_cam[255] >> 11) == 31,
          "M5's maps: golden 0x%04X..0x%04X, iron black 0x%04X..0x%04X, cam ..0x%04X", k_m5_golden[0], k_m5_golden[255],
          k_m5_ironblack[0], k_m5_ironblack[255], k_m5_cam[255]);
}

static void test_orient(void)
{
    static uint8_t in[THERMAL_MAX_PX], o[THERMAL_MAX_PX];
    memset(in, 0, sizeof in);
    in[0] = 255;                        // the sensor's top left
    in[23 * 32] = 128;                  // its bottom left
    auto at = [&](int x, int y) { return o[y * 32 + x]; };
    CHECK(THERMAL_ORIENT_DEFAULT == THERMAL_MIRROR, "mirrored by default: the scene as one sees it behind the camera");
    thermal_orient(in, o, 32, 24, THERMAL_ORIENT_DEFAULT);
    CHECK(at(31, 0) == 255 && at(31, 23) == 128 && at(0, 0) == 0, "default: the sensor's top left at the top right");
    thermal_orient(in, o, 32, 24, 0);
    CHECK(at(0, 0) == 255 && at(0, 23) == 128 && at(31, 0) == 0, "as read: where it was");
    thermal_orient(in, o, 32, 24, THERMAL_FLIP);
    CHECK(at(0, 23) == 255 && at(0, 0) == 128, "flipped: the bottom left");
    thermal_orient(in, o, 32, 24, THERMAL_MIRROR | THERMAL_FLIP);
    CHECK(at(31, 23) == 255 && at(31, 0) == 128, "both: the bottom right");
    // 8 x 8 (the Grid-EYE) the same way
    memset(in, 0, 64);
    in[0] = 9;
    thermal_orient(in, o, 8, 8, THERMAL_MIRROR);
    CHECK(o[7] == 9 && o[0] == 0, "8 x 8: the top right");

    // through the S3's assembly, as the screen and the phone get it
    link_thermal_t h = {};
    static float t[THERMAL_MAX_PX];
    for (int i = 0; i < 32 * 24; i++) t[i] = 20;
    t[0] = 40;                          // a hand at the sensor's top left
    thermal_quantize(t, 32, 24, &h, in);
    h.addr = 0x32;
    h.chip = LINK_THERMAL_THERMAL2;
    h.amb = INT16_MIN;
    static thermal_asm_t a;
    memset(&a, 0, sizeof a);
    a.orient = THERMAL_ORIENT_DEFAULT;
    uint8_t out[LINK_PAYLOAD_MAX];
    int got = 0;
    for (int k = 0; k < 4; k++) got += thermal_asm_put(&a, out, thermal_piece(&h, in, k, out)) == 1;
    CHECK(got == 1 && a.px[31] == 255 && a.px[0] == 0 && a.h.hi == 4000, "assembled: the hand at the top right");
    a.orient = 0;
    h.seq++;
    for (int k = 0; k < 4; k++) thermal_asm_put(&a, out, thermal_piece(&h, in, k, out));
    CHECK(a.px[0] == 255 && a.px[31] == 0, "and as read with the mirror off");
}

// The older half of an MLX90640's chess board filled in where the scene moved (thermal_chess_fill):
// M5Stack's rule, measured against the camera's own last readings.
static void test_chess_fill(void)
{
    enum { W = 8, H = 6 };
    float o[W * H], d[W * H / 2];
    auto cell = [&](int x, int y) -> float & { return o[y * W + x]; };
    auto half = [&](int sub, float v) {
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                if (((x + y) & 1) == sub) cell(x, y) = v;
    };
    // the first half read: the other has nothing yet, and takes its neighbours' mean
    for (float &v : o) v = NAN;
    for (float &v : d) v = NAN;
    half(0, 30);
    cell(2, 2) = 34;
    thermal_chess_fill(o, d, W, H, 0);
    bool all = true;
    for (float v : o) all &= v == v;
    CHECK(all && fabsf(cell(2, 3) - 31) < 1e-4f && fabsf(cell(5, 0) - 30) < 1e-4f, "a whole picture from the first half: %.2f",
          cell(2, 3));
    // still: the older half keeps its own, a hot pixel in it included
    half(0, 30);
    half(1, 30);
    cell(3, 2) = 50;                    // the older half's own hot pixel
    for (float &v : d) v = 0.1f;
    thermal_chess_fill(o, d, W, H, 0);
    CHECK(cell(3, 2) == 50 && cell(1, 2) == 30, "still: kept as it was read");
    // the new half's first reading (no last one): the older half's own kept
    for (float &v : d) v = NAN;
    thermal_chess_fill(o, d, W, H, 0);
    CHECK(cell(3, 2) == 50, "no last reading: nothing taken for movement");
    // moved a degree on average about it: its neighbours' mean
    for (float &v : d) v = 1.0f;
    half(0, 32);
    thermal_chess_fill(o, d, W, H, 0);
    CHECK(cell(3, 2) == 32 && cell(1, 2) == 32 && cell(0, 1) == 32, "moved: the neighbours' mean, edges too");
    // just under a degree: kept
    half(1, 30);
    for (float &v : d) v = 0.99f;
    thermal_chess_fill(o, d, W, H, 0);
    CHECK(cell(1, 2) == 30, "under a degree: kept");
    // one neighbour moved four degrees, three still: a degree on average, filled
    half(1, 30);
    for (float &v : d) v = 0;
    d[(2 * W + 2) >> 1] = 4;            // (2, 2), next to (3, 2) and (1, 2) and (2, 1) and (2, 3)
    thermal_chess_fill(o, d, W, H, 0);
    CHECK(cell(3, 2) == 32 && cell(5, 2) == 30, "a degree on average: filled; further off: kept");
}

int main(int argc, char **argv)
{
    test_palette();
    test_extract();
    test_frame();
    test_pack();
    test_span();
    test_orient();
    test_chess_fill();
    test_opts();
    if (argc > 1) {
        FILE *f = fopen(argv[1], "w");
        if (f) {
            fputs(g_json_lines.c_str(), f);
            fclose(f);
        }
    }
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
