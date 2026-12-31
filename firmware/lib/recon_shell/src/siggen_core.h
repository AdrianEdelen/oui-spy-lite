#pragma once
/**
 * siggen_core.h - SIGGEN, the Recon's C5 as a test signal generator (for a Faraday cage): what it
 * can send and every number behind it. Shared by the C5's scanner image (sky-spy-c5/src/siggen.c,
 * its test mode), the S3 (app_siggen.cpp: the module and the `siggen` verb) and the host tests
 * (test/host/siggen_test.cpp). Header-only, C and C++, nothing beyond the C library.
 *
 * The C5 sends through Espressif's RF test API (esp_phy_cert_test.h, the certification test
 * library of esp-phy-lib), so only what that API makes:
 *   SG_CW    CARRIER        an unmodulated carrier (esp_phy_wifi_tx_tone): STEADY, or a waveform
 *                           made of it: PULSE (keyed on and off), SQUARE, SINE, SAWTOOTH, TRIANGLE
 *                           (its frequency moved in that shape across a width) or HOP (see waveforms)
 *   SG_WIFI  WI-FI PACKETS  802.11b/g/a/n test frames, 20 MHz wide, at one of the 20 rates below
 *                           (esp_phy_wifi_tx): 1000 bytes with a gap of 1, 10 or 100 ms, or back to back
 *   SG_BLE   BT PACKETS     Bluetooth LE test packets (esp_phy_ble_tx): 37 bytes of PRBS9, 1010,
 *                           00001111 or 00111100 under the Bluetooth test access address 0x71764129;
 *                           LE 1M, 2M or Coded
 *   SG_BTCW  BT CARRIER     an unmodulated carrier at a Bluetooth LE channel's centre (esp_phy_bt_tx_tone)
 * Where:
 *   CARRIER and WI-FI PACKETS: a Wi-Fi channel (1-13 at 2412-2472 MHz, 14 at 2484 (802.11b only),
 *          the 20 MHz channels 36-177 at 5180-5885), or any whole MHz the Recon's SDR receives:
 *          2095-2715 and 4730-6000 (sdr_bands.h SDR_RX_*, measured on the C5). The library tunes a
 *          frequency in MHz as it is: its phy_chan_to_freq takes any number over 14 for MHz, and
 *          only 36-177 are turned into channels on the way (rftest_set_chan), so 2095 and up reach
 *          the PLL unchanged, on the 2.4 GHz path below 3001 MHz and the 5 GHz path from 3001
 *          (phy_chip_set_chan). esp_phy_cert_test.h itself documents channels 1-14 only.
 *          From 3001 MHz the OFDM rates only, as at 5 GHz.
 *   BT PACKETS and BT CARRIER: Bluetooth LE's 40 RF channels, 2402-2480 MHz every 2 MHz (BLE's own
 *          numbers: 37 2402, 38 2426, 39 2480 for advertising, 0-36 between): its baseband tunes
 *          nothing else.
 * No modulation of its own (the waveforms move the carrier, on and off or across frequencies), no
 * 40 MHz (the library picks the second half of a 40 MHz channel itself, below the primary at 5 GHz:
 * channel 36 would spill under the band), no 802.11ax / 802.11ac rates, no 802.15.4 (the C5's
 * library has 802.15.4 test calls, but esp_phy_cert_test.h does not document them), nothing
 * outside the SDR's two ranges.
 *
 * Power is att: whole dB under the most the API gives the kind (0 = that most), down to
 * sg_att_max(kind), the least: the default, every time the module opens or the kind changes.
 * The limits keep every number the library gets inside the range it handles; past them it
 * wraps round to more power, not less (read from the C5's librftest, esp-phy-lib 3d57415):
 *   CARRIER     backoff in 0.25 dB: the tone's attenuation index is a channel offset + backoff
 *               + 32 kept in a signed byte; past 127 it is negative and the library clamps it
 *               to 0, the most power. 15 dB (60), and before every carrier the C5 bounds the
 *               offset from the PHY's calibration bytes, for either band's formula, and keeps the
 *               index at 120 or under (siggen.c), whatever its calibration holds.
 *   WI-FI       backoff in 0.25 dB, a signed byte the PHY takes from its most power (a signed
 *               byte again, about 80 for 20 dBm): negative would be over the most. 16 dB (64)
 *               keeps the PHY's target at about 4 dBm or over, inside what ESP-IDF's own power
 *               setting asks of it.
 *   BT PACKETS  level 0-15, about (level - 8) x 3 dBm (+21 .. -24 dBm): att 0-45, 3 dB steps.
 *   BT CARRIER  power in 0.25 dB; the tone's attenuation is power + 40, which turns into gain
 *               past 128. 20 dB (80).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "link_proto.h"

enum { SG_CW = 0, SG_WIFI = 1, SG_BLE = 2, SG_BTCW = 3, SG_KINDS = 4 };

static const char *const k_sg_kind_name[SG_KINDS] = { "CARRIER", "WI-FI PACKETS", "BT PACKETS", "BT CARRIER" };
static const char *const k_sg_kind_id[SG_KINDS] = { "carrier", "wifi", "ble", "btcarrier" };   /* console, JSON */

static inline bool sg_is_wifi(uint8_t kind) { return kind == SG_CW || kind == SG_WIFI; }
/* The kinds that tune any MHz of the SDR's ranges. */
static inline bool sg_free_ok(uint8_t kind) { return kind == SG_CW || kind == SG_WIFI; }

/* ------------------------------------------------------------------ the ranges */
/* What the Recon's SDR receives (sdr_bands.h SDR_RX_24_LO .. SDR_RX_5_HI; the host test holds the
 * two the same), and where the PHY changes to its 5 GHz path. */
#define SG_FREE_24_LO 2095u
#define SG_FREE_24_HI 2715u
#define SG_FREE_5_LO  4730u
#define SG_FREE_5_HI  6000u
#define SG_PHY_5G_MHZ 3001u

static inline bool sg_mhz_ok(unsigned mhz)
{
    return (mhz >= SG_FREE_24_LO && mhz <= SG_FREE_24_HI) || (mhz >= SG_FREE_5_LO && mhz <= SG_FREE_5_HI);
}

/* The two ranges as one axis, the gap taken out (as the SDR scrolls: up past 2715 goes on at 4730,
 * down past 4730 at 2715): 2095 .. 3986. */
#define SG_GAP (SG_FREE_5_LO - SG_FREE_24_HI - 1u)
static inline long sg_axis(unsigned mhz) { return mhz <= SG_FREE_24_HI ? (long)mhz : (long)mhz - (long)SG_GAP; }
static inline unsigned sg_from_axis(long v)
{
    long lo = SG_FREE_24_LO, hi = (long)SG_FREE_5_HI - (long)SG_GAP;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v <= (long)SG_FREE_24_HI ? (unsigned)v : (unsigned)(v + (long)SG_GAP);
}
/* delta MHz on from mhz, across the gap, held inside the ranges. */
static inline unsigned sg_free_step(unsigned mhz, long delta)
{
    if (!sg_mhz_ok(mhz)) mhz = SG_FREE_24_LO;
    return sg_from_axis(sg_axis(mhz) + delta);
}

/* ------------------------------------------------------------------ channels */
static const uint8_t k_sg_wifi_ch[] = {
    1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  36,  40,  44,  48,  52,  56,  60,
    64,  100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165, 169, 173, 177,
};
#define SG_WIFI_NCH ((int)sizeof(k_sg_wifi_ch))
#define SG_BLE_NCH  40

static inline int sg_nch(uint8_t kind) { return sg_is_wifi(kind) ? SG_WIFI_NCH : SG_BLE_NCH; }

/* The kind's i-th channel in frequency order. */
static inline uint8_t sg_ch_at(uint8_t kind, int i)
{
    if (i < 0) i = 0;
    if (i >= sg_nch(kind)) i = sg_nch(kind) - 1;
    return sg_is_wifi(kind) ? k_sg_wifi_ch[i] : (uint8_t)i;
}

/* Where a channel sits on the kind's grid, -1 off it. */
static inline int sg_ch_index(uint8_t kind, uint8_t ch)
{
    if (kind >= SG_KINDS) return -1;
    if (!sg_is_wifi(kind)) return ch < SG_BLE_NCH ? ch : -1;
    for (int i = 0; i < SG_WIFI_NCH; ++i)
        if (k_sg_wifi_ch[i] == ch) return i;
    return -1;
}

/* A grid channel's centre in MHz, 0 off the grid. */
static inline unsigned sg_mhz(uint8_t kind, uint8_t ch)
{
    if (sg_ch_index(kind, ch) < 0) return 0;
    if (!sg_is_wifi(kind)) return 2402u + 2u * ch;
    if (ch == 14) return 2484u;
    if (ch <= 13) return 2407u + 5u * ch;
    return 5000u + 5u * ch;
}

/* The grid channel centred on mhz, 0 for none. */
static inline uint8_t sg_ch_of_mhz(uint8_t kind, unsigned mhz)
{
    for (int i = 0; i < sg_nch(kind); ++i)
        if (sg_mhz(kind, sg_ch_at(kind, i)) == mhz) return sg_ch_at(kind, i);
    return 0;                            /* BLE: RF channel 0 is 2402, so check sg_mhz of what comes back */
}

/* Bluetooth LE's own number for an RF channel (37 2402, 38 2426, 39 2480; data 0-36 between), and
 * back (-1 for no such number). */
static inline int sg_ble_num(uint8_t rf)
{
    if (rf == 0) return 37;
    if (rf == 12) return 38;
    if (rf == 39) return 39;
    if (rf >= SG_BLE_NCH) return -1;
    return rf < 12 ? rf - 1 : rf - 2;
}
static inline int sg_ble_rf(int num)
{
    if (num == 37) return 0;
    if (num == 38) return 12;
    if (num == 39) return 39;
    if (num < 0 || num > 36) return -1;
    return num <= 10 ? num + 1 : num + 2;
}

/* The next (dir > 0) or previous grid channel; the same at either end (no jump across bands). */
static inline uint8_t sg_ch_step(uint8_t kind, uint8_t ch, int dir)
{
    int i = sg_ch_index(kind, ch);
    if (i < 0) return sg_ch_at(kind, 0);
    i += dir > 0 ? 1 : dir < 0 ? -1 : 0;
    if (i < 0) i = 0;
    if (i >= sg_nch(kind)) i = sg_nch(kind) - 1;
    return sg_ch_at(kind, i);
}

/* The Wi-Fi grid channel next above (dir > 0) or below a frequency off the grid; the end one past
 * either end. */
static inline uint8_t sg_ch_near(unsigned mhz, int dir)
{
    for (int k = 0; k < SG_WIFI_NCH; ++k) {
        int i = dir > 0 ? k : SG_WIFI_NCH - 1 - k;
        unsigned f = sg_mhz(SG_CW, k_sg_wifi_ch[i]);
        if (dir > 0 ? f > mhz : f < mhz) return k_sg_wifi_ch[i];
    }
    return dir > 0 ? k_sg_wifi_ch[SG_WIFI_NCH - 1] : k_sg_wifi_ch[0];
}

/* "CH 36" / "BLE 37": the channel as a person names it. */
static inline void sg_ch_text(uint8_t kind, uint8_t ch, char *out, size_t n)
{
    if (!n) return;
    char num[8];
    int v = sg_is_wifi(kind) ? (int)ch : sg_ble_num(ch);
    int k = 0;
    if (v < 0) v = 0;
    do { num[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 7);
    const char *pre = sg_is_wifi(kind) ? "CH " : "BLE ";
    size_t o = 0;
    for (const char *p = pre; *p && o + 1 < n; ++p) out[o++] = *p;
    while (k > 0 && o + 1 < n) out[o++] = num[--k];
    out[o] = 0;
}

/* ------------------------------------------------------------------- presets */
/* Places on the SDR's spectrum to send at, by the names the SDR's shortcuts use where they meet
 * (app_sdr.cpp), at a frequency inside each: the advertising and common channels, the cellular
 * bands the C5 hears, 4.9 public safety, C-V2X, 5.8 GHz FPV, and the ranges' four ends. The FPV
 * channels themselves are the S3's (shell_channel_nominal_mhz). */
typedef struct { const char *name; uint16_t mhz; } sg_preset_t;
static const sg_preset_t k_sg_presets[] = {
    { "BLE 37", 2402 },     { "BLE 38", 2426 },    { "BLE 39", 2480 },     { "WI-FI 1", 2412 },
    { "WI-FI 6", 2437 },    { "WI-FI 11", 2462 },  { "UNII-1", 5180 },     { "UNII-2A", 5260 },
    { "UNII-2C", 5500 },    { "UNII-3", 5745 },    { "UNII-4", 5865 },     { "WI-FI 6E", 5955 },
    { "B1 / B66", 2155 },   { "B40", 2350 },       { "N41 LOW", 2545 },    { "N41 HIGH", 2640 },
    { "N79", 4865 },        { "4.9 SAFETY", 4965 }, { "C-V2X", 5915 },     { "FPV 5.8", 5800 },
    { "2.4 LOW", 2095 },    { "2.4 TOP", 2715 },   { "5 LOW", 4730 },      { "5 TOP", 6000 },
};
#define SG_NPRESET ((int)(sizeof(k_sg_presets) / sizeof(k_sg_presets[0])))

/* A preset by its name, any case, spaces / dashes / slashes / dots ignored ("n41low", "fpv5.8",
 * "unii-1", "b1/b66"); -1 for none. */
static inline int sg_preset_find(const char *s)
{
    if (!s) return -1;
    for (int i = 0; i < SG_NPRESET; ++i) {
        const char *a = s, *b = k_sg_presets[i].name;
        for (;;) {
            while (*a == ' ' || *a == '-' || *a == '/' || *a == '.') ++a;
            while (*b == ' ' || *b == '-' || *b == '/' || *b == '.') ++b;
            int ca = *a >= 'A' && *a <= 'Z' ? *a - 'A' + 'a' : *a, cb = *b >= 'A' && *b <= 'Z' ? *b - 'A' + 'a' : *b;
            if (ca != cb) break;
            if (!ca) return i;
            ++a, ++b;
        }
    }
    return -1;
}

/* ----------------------------------------------------------------- waveforms */
/* CARRIER: what it does. The library gives one unmodulated tone, which the C5 can key on and off
 * and retune (each a call of the library's, a millisecond or two): every waveform is made of
 * those, at most one change every SG_DWELL_MIN_MS. So they are slow shapes a receiver sees move,
 * not audio-rate modulation (the library has none).
 *   STEADY    on one frequency
 *   PULSE     keyed on and off: on for the DUTY's share of each PERIOD, off for the rest
 *   SQUARE    the frequency jumps between the WIDTH's two edges, half a PERIOD on each
 *   SINE      the frequency follows a sine across the WIDTH, once a PERIOD
 *   SAWTOOTH  the frequency climbs the WIDTH in even steps, once a PERIOD, then jumps back down
 *   TRIANGLE  the frequency climbs the WIDTH and comes back down, once a PERIOD
 *   HOP       a whole MHz inside the WIDTH at random (never the same twice running), every PERIOD
 * The WIDTH is centred on the frequency and cut at its range's ends (never across the gap); every
 * frequency is a whole MHz. */
enum {
    SG_WAVE_STEADY = 0, SG_WAVE_PULSE = 1, SG_WAVE_SQUARE = 2, SG_WAVE_SINE = 3, SG_WAVE_SAW = 4, SG_WAVE_TRIANGLE = 5,
    SG_WAVE_HOP = 6, SG_NWAVE = 7
};
static const char *const k_sg_wave_name[SG_NWAVE] = { "STEADY", "PULSE", "SQUARE", "SINE", "SAWTOOTH", "TRIANGLE", "HOP" };
static const char *const k_sg_wave_id[SG_NWAVE] = { "steady", "pulse", "square", "sine", "sawtooth", "triangle", "hop" };
static const uint8_t k_sg_width_mhz[] = { 2, 4, 10, 20, 40, 80, 160 };
static const uint16_t k_sg_period_ms[] = { 20, 50, 100, 200, 500, 1000, 2000, 5000 };
static const uint8_t k_sg_pduty_pct[] = { 10, 25, 50, 75, 90 };
#define SG_NWIDTH  ((int)sizeof(k_sg_width_mhz))
#define SG_NPERIOD ((int)(sizeof(k_sg_period_ms) / sizeof(k_sg_period_ms[0])))
#define SG_NPDUTY  ((int)sizeof(k_sg_pduty_pct))
#define SG_WIDTH_20  3
#define SG_PERIOD_1S 5
#define SG_PDUTY_50  2
#define SG_DWELL_MIN_MS 10u              /* the shortest time on one frequency (a retune is 1-2 ms) */
#define SG_WAVE_MAX_N   64u              /* the most frequencies a cycle goes through */

/* What a waveform uses: a WIDTH (all that move the frequency), a PERIOD (all but STEADY). */
static inline bool sg_wave_wide(uint8_t wave) { return wave >= SG_WAVE_SQUARE && wave < SG_NWAVE; }
static inline bool sg_wave_timed(uint8_t wave) { return wave != SG_WAVE_STEADY && wave < SG_NWAVE; }

/* The band a waveform covers round mhz: the WIDTH centred on it, cut at the ends of mhz's range. */
static inline void sg_wave_band(unsigned mhz, uint8_t width, unsigned *lo, unsigned *hi)
{
    unsigned rlo = mhz <= SG_FREE_24_HI ? SG_FREE_24_LO : SG_FREE_5_LO;
    unsigned rhi = mhz <= SG_FREE_24_HI ? SG_FREE_24_HI : SG_FREE_5_HI;
    unsigned half = k_sg_width_mhz[width < SG_NWIDTH ? width : 0] / 2u;
    *lo = mhz < rlo + half ? rlo : mhz - half;
    *hi = mhz + half > rhi ? rhi : mhz + half;
}

/* How many frequencies a cycle of the shape goes through: SQUARE 2, the others as many as the
 * PERIOD allows at SG_DWELL_MIN_MS each, up to SG_WAVE_MAX_N; a SINE a multiple of 4, so its peaks
 * are among them (at least 4: 5 ms each in a 20 ms period). */
static inline uint32_t sg_wave_samples(uint8_t wave, uint32_t period_ms)
{
    if (wave == SG_WAVE_SQUARE || wave == SG_WAVE_PULSE) return 2u;
    uint32_t n = period_ms / SG_DWELL_MIN_MS;
    if (n > SG_WAVE_MAX_N) n = SG_WAVE_MAX_N;
    if (wave == SG_WAVE_SINE) return n < 4u ? 4u : n / 4u * 4u;
    return n < 2u ? 2u : n;
}

/* A sine's 64 points, -127 .. 127. */
static const int8_t k_sg_sin64[64] = {
    0,   12,   25,   37,   49,   60,   71,   81,   90,   98,   106,  112,  117,  122,  125,  126,
    127, 126,  125,  122,  117,  112,  106,  98,   90,   81,   71,   60,   49,   37,   25,   12,
    0,   -12,  -25,  -37,  -49,  -60,  -71,  -81,  -90,  -98,  -106, -112, -117, -122, -125, -126,
    -127, -126, -125, -122, -117, -112, -106, -98, -90,  -81,  -71,  -60,  -49,  -37,  -25,  -12,
};

/* Point k of n of one cycle of the shape, -127 (the bottom of the width) .. 127 (its top). */
static inline int sg_shape(uint8_t wave, uint32_t k, uint32_t n)
{
    if (n < 2u) return 0;
    k %= n;
    switch (wave) {
    case SG_WAVE_SQUARE: return 2u * k < n ? -127 : 127;
    case SG_WAVE_SINE: return k_sg_sin64[(k * 64u / n) & 63u];
    case SG_WAVE_SAW: return -127 + (int)(254u * k / (n - 1u));
    case SG_WAVE_TRIANGLE: {
        uint32_t h = n / 2u;                         /* up in h steps, down in the rest */
        if (k <= h) return h ? -127 + (int)(254u * k / h) : 0;
        return 127 - (int)(254u * (k - h) / (n - h));
    }
    default: return 0;
    }
}

/* WI-FI PACKETS: the gap between 1000-byte frames (duty). */
enum { SG_GAP_1MS = 0, SG_GAP_NONE = 1, SG_GAP_10MS = 2, SG_GAP_100MS = 3, SG_NGAP = 4 };
static const char *const k_sg_gap_name[SG_NGAP] = { "1 MS", "NONE", "10 MS", "100 MS" };
static const char *const k_sg_gap_id[SG_NGAP] = { "1ms", "none", "10ms", "100ms" };
static const uint32_t k_sg_gap_us[SG_NGAP] = { 1000, 0, 10000, 100000 };

/* BT PACKETS: the payload, by esp_phy_ble_type_t's names (PRBS9 2, 1010 0, 00001111 1, 00111100 4). */
enum { SG_PAT_PRBS9 = 0, SG_PAT_1010 = 1, SG_PAT_00001111 = 2, SG_PAT_00111100 = 3, SG_NPAT = 4 };
static const char *const k_sg_pat_name[SG_NPAT] = { "PRBS9", "1010", "00001111", "00111100" };
static const char *const k_sg_pat_id[SG_NPAT] = { "prbs9", "1010", "00001111", "00111100" };
static const uint8_t k_sg_pat_api[SG_NPAT] = { 2, 0, 1, 4 };

/* --------------------------------------------------------------------- rates */
typedef struct {
    uint8_t phy;            /* esp_phy_wifi_rate_t */
    char name[6];
    uint8_t dsss;           /* 802.11b: the 2.4 GHz path only (and the only rates on channel 14) */
} sg_rate_t;

static const sg_rate_t k_sg_wifi_rate[] = {
    { 0x00, "1M", 1 },    { 0x01, "2M", 1 },    { 0x02, "5.5M", 1 },  { 0x03, "11M", 1 },   { 0x0b, "6M", 0 },
    { 0x0f, "9M", 0 },    { 0x0a, "12M", 0 },   { 0x0e, "18M", 0 },   { 0x09, "24M", 0 },   { 0x0d, "36M", 0 },
    { 0x08, "48M", 0 },   { 0x0c, "54M", 0 },   { 0x10, "MCS0", 0 },  { 0x11, "MCS1", 0 },  { 0x12, "MCS2", 0 },
    { 0x13, "MCS3", 0 },  { 0x14, "MCS4", 0 },  { 0x15, "MCS5", 0 },  { 0x16, "MCS6", 0 },  { 0x17, "MCS7", 0 },
};
#define SG_WIFI_NRATE ((int)(sizeof(k_sg_wifi_rate) / sizeof(k_sg_wifi_rate[0])))
#define SG_RATE_1M    0
#define SG_RATE_6M    4     /* the Wi-Fi default: OFDM, either band */

/* esp_phy_ble_rate_t's order: 1M, 2M, Coded S8 (125 kb/s), Coded S2 (500 kb/s). */
static const char *const k_sg_ble_rate[] = { "1M", "2M", "S8 125K", "S2 500K" };
#define SG_BLE_NRATE 4

static inline int sg_nrate(uint8_t kind) { return kind == SG_WIFI ? SG_WIFI_NRATE : kind == SG_BLE ? SG_BLE_NRATE : 0; }
static inline const char *sg_rate_name(uint8_t kind, uint8_t rate)
{
    if (kind == SG_WIFI && rate < SG_WIFI_NRATE) return k_sg_wifi_rate[rate].name;
    if (kind == SG_BLE && rate < SG_BLE_NRATE) return k_sg_ble_rate[rate];
    return "";
}

/* A rate the kind can send there (a grid channel, or mhz when not 0): 802.11b on the 2.4 GHz path
 * only, and nothing else on channel 14. The carriers have no rate (0). */
static inline bool sg_rate_ok_at(uint8_t kind, uint8_t ch, unsigned mhz, uint8_t rate)
{
    if (kind == SG_WIFI) {
        if (rate >= SG_WIFI_NRATE) return false;
        if (mhz) return sg_mhz_ok(mhz) && (mhz < SG_PHY_5G_MHZ || !k_sg_wifi_rate[rate].dsss);
        if (sg_ch_index(kind, ch) < 0) return false;
        if (ch == 14) return k_sg_wifi_rate[rate].dsss;
        if (ch > 14) return !k_sg_wifi_rate[rate].dsss;
        return true;
    }
    if (kind == SG_BLE) return rate < SG_BLE_NRATE;
    return rate == 0;
}
static inline bool sg_rate_ok(uint8_t kind, uint8_t ch, uint8_t rate) { return sg_rate_ok_at(kind, ch, 0, rate); }

/* The rate to use there: the one asked for if it can, else the place's default. */
static inline uint8_t sg_rate_fit_at(uint8_t kind, uint8_t ch, unsigned mhz, uint8_t rate)
{
    if (sg_rate_ok_at(kind, ch, mhz, rate)) return rate;
    if (kind == SG_WIFI) return !mhz && ch == 14 ? SG_RATE_1M : SG_RATE_6M;
    return 0;
}
static inline uint8_t sg_rate_fit(uint8_t kind, uint8_t ch, uint8_t rate) { return sg_rate_fit_at(kind, ch, 0, rate); }

/* --------------------------------------------------------------------- power */
static inline uint8_t sg_att_max(uint8_t kind)
{
    switch (kind) {
    case SG_CW: return 15;
    case SG_WIFI: return 16;
    case SG_BLE: return 45;
    case SG_BTCW: return 20;
    default: return 0;
    }
}
/* The module's choices: 0, step, 2 step .. sg_att_max (BT packets: every level). */
static inline uint8_t sg_att_step(uint8_t kind) { return kind == SG_WIFI || kind == SG_BTCW ? 4 : 3; }
static inline int sg_natt(uint8_t kind) { return kind < SG_KINDS ? sg_att_max(kind) / sg_att_step(kind) + 1 : 0; }
static inline uint8_t sg_att_at(uint8_t kind, int i)
{
    int a = i * sg_att_step(kind);
    return (uint8_t)(a < 0 ? 0 : a > sg_att_max(kind) ? sg_att_max(kind) : a);
}
static inline bool sg_att_ok(uint8_t kind, uint8_t att)
{
    return kind < SG_KINDS && att <= sg_att_max(kind) && (kind != SG_BLE || att % 3 == 0);
}
/* "MAX" or "-15 DB". */
static inline void sg_att_text(uint8_t att, char *out, size_t n)
{
    if (n < 8) { if (n) out[0] = 0; return; }
    if (!att) { memcpy(out, "MAX", 4); return; }
    size_t o = 0;
    out[o++] = '-';
    if (att >= 10) out[o++] = (char)('0' + att / 10 % 10);
    out[o++] = (char)('0' + att % 10);
    memcpy(out + o, " DB", 4);
}

/* ---------------------------------------------------------------- the check */
/* Where a wish sends, MHz. */
static inline unsigned sg_wish_mhz(const link_siggen_t *c) { return c->mhz ? c->mhz : sg_mhz(c->kind, c->ch); }

/* Why the C5 must not send this, or NULL: it sends nothing this does not pass. */
static inline const char *sg_check(const link_siggen_t *c)
{
    if (c->kind >= SG_KINDS) return "kind";
    if (c->mhz) {
        if (!sg_free_ok(c->kind) || c->ch) return "channel";
        if (!sg_mhz_ok(c->mhz)) return "frequency";
    } else if (sg_ch_index(c->kind, c->ch) < 0) {
        return "channel";
    }
    if (!sg_att_ok(c->kind, c->att)) return "power";
    if (!sg_rate_ok_at(c->kind, c->ch, c->mhz, c->rate)) return "rate";
    if (c->duty >= (c->kind == SG_WIFI ? SG_NGAP : c->kind == SG_CW ? SG_NPDUTY : 1)) return "duty";
    if (c->wave >= (c->kind == SG_CW ? SG_NWAVE : 1)) return "wave";
    if (c->width >= SG_NWIDTH || c->period >= SG_NPERIOD) return "wave";
    if (c->pat >= (c->kind == SG_BLE ? SG_NPAT : 1)) return "pattern";
    return NULL;
}

/* Two wishes that send the same thing (seq aside). */
static inline bool sg_same(const link_siggen_t *a, const link_siggen_t *b)
{
    return a->kind == b->kind && a->ch == b->ch && a->mhz == b->mhz && a->att == b->att && a->rate == b->rate &&
           a->duty == b->duty && a->wave == b->wave && a->width == b->width && a->period == b->period && a->pat == b->pat;
}

/* A wish off the link: as many of its bytes as came (6 from a display before mhz, 8 from one
 * before the waveforms: the rest 0, steady on its place). False for less than the first six. */
static inline bool sg_wish_from(const uint8_t *p, int len, link_siggen_t *w)
{
    if (len < 6) return false;
    memset(w, 0, sizeof(*w));
    memcpy(w, p, (size_t)(len < (int)sizeof(*w) ? len : (int)sizeof(*w)));
    return true;
}

/* --------------------------------------------------------- the API's numbers */
#define SG_WIFI_LEN      1000u          /* esp_phy_wifi_tx: bytes a frame (PSDU) */
#define SG_BLE_LEN       37u            /* esp_phy_ble_tx: payload bytes, as the header advises */
#define SG_BLE_SYNC      0x71764129u    /* the Bluetooth test access address */
#define SG_BLE_PRBS9     2u             /* esp_phy_ble_type_t PHY_BLE_TYPE_prbs9 */

typedef struct {
    uint32_t chan;          /* Wi-Fi channel number or MHz (2095 and up, as the library takes it), or BLE RF channel */
    uint32_t backoff;       /* CARRIER / WI-FI: 0.25 dB under the most; BT CARRIER: its power, the same */
    uint32_t level;         /* BT PACKETS: 0-15 */
    uint8_t rate;           /* esp_phy_wifi_rate_t / esp_phy_ble_rate_t */
    uint8_t pattern;        /* BT PACKETS: esp_phy_ble_type_t */
    bool contin;            /* WI-FI: back to back (esp_phy_tx_contin_en) */
    uint32_t len, gap_us;   /* WI-FI: esp_phy_wifi_tx's length_byte and packet_delay */
    uint8_t wave;           /* CARRIER: SG_WAVE_* */
    uint32_t centre, half;  /* CARRIER: the frequency, half the width (MHz) */
    uint32_t lo, hi;        /* CARRIER: the band its waveform covers (MHz, 2095 and up); steady and pulse: the frequency */
    uint32_t n;             /* CARRIER square .. triangle: frequencies a cycle (sg_wave_end_ms) */
    uint32_t dwell_ms;      /* CARRIER square .. triangle: the shortest on one of them; hop: on each frequency */
    uint32_t on_ms, off_ms; /* CARRIER pulse */
    uint32_t period_ms;     /* CARRIER: the PERIOD, which a cycle takes exactly */
} sg_api_t;

/* What the C5 hands the API for a wish; false (and nothing filled in) when sg_check refuses it. */
static inline bool sg_api(const link_siggen_t *c, sg_api_t *a)
{
    if (sg_check(c)) return false;
    memset(a, 0, sizeof(*a));
    a->chan = c->mhz ? c->mhz : c->ch;
    switch (c->kind) {
    case SG_CW: {
        a->backoff = 4u * c->att;                                               /* <= 60 */
        a->wave = c->wave;
        unsigned f = sg_wish_mhz(c);                                            /* the MHz, also for a channel */
        uint32_t period = k_sg_period_ms[c->period];
        a->centre = a->lo = a->hi = f;
        if (sg_wave_wide(c->wave)) {
            unsigned lo, hi;
            sg_wave_band(f, c->width, &lo, &hi);
            a->lo = lo;
            a->hi = hi;
            a->half = k_sg_width_mhz[c->width] / 2u;
        }
        a->period_ms = period;
        a->n = sg_wave_samples(c->wave, period);
        a->dwell_ms = c->wave == SG_WAVE_HOP ? period : period / a->n;
        if (c->wave == SG_WAVE_PULSE) {
            a->on_ms = period * k_sg_pduty_pct[c->duty] / 100u;
            a->off_ms = period - a->on_ms;
        }
        break;
    }
    case SG_WIFI:
        a->backoff = 4u * c->att;                                               /* <= 64 */
        a->rate = k_sg_wifi_rate[c->rate].phy;
        a->contin = c->duty == SG_GAP_NONE;
        a->len = SG_WIFI_LEN;
        a->gap_us = k_sg_gap_us[c->duty];
        break;
    case SG_BLE:
        a->level = 15u - c->att / 3u;                                           /* 15 .. 0 */
        a->rate = c->rate;
        a->pattern = k_sg_pat_api[c->pat];
        a->len = SG_BLE_LEN;
        break;
    case SG_BTCW: a->backoff = 4u * c->att; break;                              /* <= 80 */
    }
    return true;
}

/* Point k of a cycle of the carrier's waveform (SQUARE .. TRIANGLE): its whole MHz, inside lo .. hi. */
static inline uint32_t sg_wave_mhz(const sg_api_t *a, uint32_t k)
{
    int s = sg_shape(a->wave, k, a->n);
    long off = ((long)s * (long)a->half + (s >= 0 ? 63 : -63)) / 127;
    long f = (long)a->centre + off;
    if (f < (long)a->lo) f = (long)a->lo;
    if (f > (long)a->hi) f = (long)a->hi;
    return (uint32_t)f;
}

/* When point k of a cycle (SQUARE .. TRIANGLE) ends, ms from the cycle's start: the PERIOD shared
 * out among the n points to the millisecond (dwell_ms or one more each), so a cycle takes the
 * PERIOD exactly, not n * dwell_ms (64 points of 15 ms would make 1 s a 960 ms cycle). */
static inline uint32_t sg_wave_end_ms(const sg_api_t *a, uint32_t k)
{
    return a->n ? (uint32_t)((uint64_t)a->period_ms * (k % a->n + 1u) / a->n) : a->period_ms;
}

/* ------------------------------------------------------------------- console */
static inline int sg_lower(int ch) { return ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch; }
static inline bool sg_eq(const char *a, const char *b)
{
    while (*a && *b && sg_lower((unsigned char)*a) == sg_lower((unsigned char)*b)) ++a, ++b;
    return !*a && !*b;
}
/* A whole number, nothing after it but "db" / "mhz" (any case); false for anything else. */
static inline bool sg_num(const char *s, long *v, const char *unit)
{
    if (!s || !*s) return false;
    char *e = NULL;
    long x = strtol(s, &e, 10);
    if (e == s) return false;
    if (*e && !(unit && sg_eq(e, unit))) return false;
    *v = x;
    return true;
}

/* carrier | wifi | ble | btcarrier, and the obvious other names; -1 for none. */
static inline int sg_parse_kind(const char *s)
{
    static const struct { const char *w; int k; } k[] = {
        { "carrier", SG_CW }, { "cw", SG_CW },        { "tone", SG_CW },        { "wificarrier", SG_CW },
        { "wifi", SG_WIFI },  { "packets", SG_WIFI }, { "wifipackets", SG_WIFI }, { "ble", SG_BLE },
        { "bt", SG_BLE },     { "btpackets", SG_BLE }, { "blepackets", SG_BLE }, { "btcarrier", SG_BTCW },
        { "btcw", SG_BTCW },  { "blecarrier", SG_BTCW }, { "bttone", SG_BTCW },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); ++i)
        if (sg_eq(s, k[i].w)) return k[i].k;
    return -1;
}

/* A channel of the kind's grid: Wi-Fi by its number or its MHz; BLE by BLE's number (0-39) or its
 * MHz. False for anything off the grid. */
static inline bool sg_parse_ch(uint8_t kind, const char *s, uint8_t *ch)
{
    long v;
    if (kind >= SG_KINDS || !(sg_num(s, &v, "mhz"))) return false;
    if (v >= 2400) {
        for (int i = 0; i < sg_nch(kind); ++i)
            if (sg_mhz(kind, sg_ch_at(kind, i)) == (unsigned long)v) { *ch = sg_ch_at(kind, i); return true; }
        return false;
    }
    if (sg_is_wifi(kind)) {
        if (v < 1 || v > 255 || sg_ch_index(kind, (uint8_t)v) < 0) return false;
        *ch = (uint8_t)v;
        return true;
    }
    int rf = sg_ble_rf((int)v);
    if (rf < 0) return false;
    *ch = (uint8_t)rf;
    return true;
}

/* A frequency, whole MHz ("5800", "5800mhz"), inside the SDR's ranges; false otherwise. */
static inline bool sg_parse_mhz(const char *s, unsigned *mhz)
{
    long v;
    if (!sg_num(s, &v, "mhz") || v < 0 || !sg_mhz_ok((unsigned)v)) return false;
    *mhz = (unsigned)v;
    return true;
}

/* A rate the kind has, by its name ("6m", "6", "5.5", "mcs7"; "1m", "2m", "s8", "125k", "s2",
 * "500k"); -1 for none. Whether the place takes it is sg_rate_ok_at's. */
static inline int sg_parse_rate(uint8_t kind, const char *s)
{
    if (!s || !*s) return -1;
    if (kind == SG_WIFI) {
        for (int i = 0; i < SG_WIFI_NRATE; ++i) {
            const char *n = k_sg_wifi_rate[i].name;
            if (sg_eq(s, n)) return i;
            size_t l = strlen(n);
            if (n[l - 1] == 'M' && strlen(s) == l - 1 && !strncmp(s, n, l - 1)) return i;   /* "6" for "6M" */
        }
        return -1;
    }
    if (kind == SG_BLE) {
        static const struct { const char *w; int r; } k[] = {
            { "1m", 0 }, { "2m", 1 }, { "s8", 2 }, { "125k", 2 }, { "coded", 2 }, { "s2", 3 }, { "500k", 3 },
        };
        for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); ++i)
            if (sg_eq(s, k[i].w)) return k[i].r;
    }
    return -1;
}

/* Power as dB under the most: "max", "min", "15", "-15", "15db". BT packets go by 3 dB: between
 * two levels, the weaker. False past the kind's least. */
static inline bool sg_parse_att(uint8_t kind, const char *s, uint8_t *att)
{
    if (kind >= SG_KINDS || !s) return false;
    if (sg_eq(s, "max")) { *att = 0; return true; }
    if (sg_eq(s, "min")) { *att = sg_att_max(kind); return true; }
    long v;
    if (!sg_num(s, &v, "db")) return false;
    if (v < 0) v = -v;
    if (kind == SG_BLE) v = (v + 2) / 3 * 3;
    if (v > sg_att_max(kind)) return false;
    *att = (uint8_t)v;
    return true;
}

/* A word of a list, any case; -1 for none. */
static inline int sg_word(const char *s, const char *const *ids, int n)
{
    if (!s) return -1;
    for (int i = 0; i < n; ++i)
        if (sg_eq(s, ids[i])) return i;
    return -1;
}
/* A number of a table ("20", "20mhz"; "100", "100ms"); -1 for one it lacks. */
static inline int sg_num_at(const char *s, const char *unit, const uint8_t *t8, const uint16_t *t16, int n)
{
    long v;
    if (!sg_num(s, &v, unit)) return -1;
    for (int i = 0; i < n; ++i)
        if ((t8 ? (long)t8[i] : (long)t16[i]) == v) return i;
    return -1;
}
/* steady | pulse | square | sine | sawtooth (saw) | triangle (tri) | hop; -1 for none. */
static inline int sg_parse_wave(const char *s)
{
    if (sg_eq(s, "saw")) return SG_WAVE_SAW;
    if (sg_eq(s, "tri")) return SG_WAVE_TRIANGLE;
    return sg_word(s, k_sg_wave_id, SG_NWAVE);
}
static inline int sg_parse_width(const char *s) { return sg_num_at(s, "mhz", k_sg_width_mhz, NULL, SG_NWIDTH); }
static inline int sg_parse_period(const char *s)
{
    if (sg_eq(s, "1s")) return SG_PERIOD_1S;
    if (sg_eq(s, "2s")) return SG_PERIOD_1S + 1;
    if (sg_eq(s, "5s")) return SG_PERIOD_1S + 2;
    return sg_num_at(s, "ms", NULL, k_sg_period_ms, SG_NPERIOD);
}
/* The pulse's on share: 10 | 25 | 50 | 75 | 90 (a "%" after it too). */
static inline int sg_parse_pduty(const char *s)
{
    long v;
    if (!sg_num(s, &v, "%")) return -1;
    for (int i = 0; i < SG_NPDUTY; ++i)
        if (k_sg_pduty_pct[i] == v) return i;
    return -1;
}
/* 1ms | none | 10ms | 100ms, and duty's old words: bursts (1 ms), full (none). */
static inline int sg_parse_gap(const char *s)
{
    if (sg_eq(s, "bursts")) return SG_GAP_1MS;
    if (sg_eq(s, "full") || sg_eq(s, "0") || sg_eq(s, "0ms")) return SG_GAP_NONE;
    int i = sg_word(s, k_sg_gap_id, SG_NGAP);
    if (i >= 0) return i;
    if (sg_eq(s, "1")) return SG_GAP_1MS;
    if (sg_eq(s, "10")) return SG_GAP_10MS;
    if (sg_eq(s, "100")) return SG_GAP_100MS;
    return -1;
}
/* prbs9 | 1010 | 00001111 | 00111100 (and 11110000, the same pattern in the order it goes out). */
static inline int sg_parse_pat(const char *s)
{
    if (sg_eq(s, "11110000")) return SG_PAT_00001111;
    return sg_word(s, k_sg_pat_id, SG_NPAT);
}

/* ------------------------------------------------------------ the module's wish */
/* What the S3's SIGGEN module holds (app_siggen.cpp): the kind, where each family sends (Wi-Fi: a
 * channel, or a frequency off the grid, freeMhz; Bluetooth: an RF channel), each family's rate, the
 * duty and the power. The least power whenever the module opens or the kind changes; a place that
 * cannot take the rate gets its default rate. */
typedef struct {
    uint8_t kind;
    uint8_t wifiCh, bleRf;
    uint16_t freeMhz;                    /* CARRIER / WI-FI PACKETS off the grid; 0: on wifiCh */
    uint8_t wifiRate, bleRate;
    uint8_t duty;                        /* WI-FI PACKETS: SG_GAP_* */
    uint8_t att;
    uint8_t wave, width, period, pduty;  /* CARRIER: SG_WAVE_*, and indexes into the width, period and on-share tables */
    uint8_t pat;                         /* BT PACKETS: SG_PAT_* */
} sg_ui_t;

static inline void sg_ui_init(sg_ui_t *u)
{
    u->kind = SG_CW;
    u->wifiCh = 6;                       /* 2437 */
    u->bleRf = 19;                       /* 2440, BLE 17 */
    u->freeMhz = 0;
    u->wifiRate = SG_RATE_6M;
    u->bleRate = 0;
    u->duty = SG_GAP_1MS;
    u->att = sg_att_max(u->kind);
    u->wave = SG_WAVE_STEADY;
    u->width = SG_WIDTH_20;
    u->period = SG_PERIOD_1S;
    u->pduty = SG_PDUTY_50;
    u->pat = SG_PAT_PRBS9;
}
static inline void sg_ui_open(sg_ui_t *u) { u->att = sg_att_max(u->kind); }
static inline uint8_t sg_ui_ch(const sg_ui_t *u) { return sg_is_wifi(u->kind) ? (u->freeMhz ? 0 : u->wifiCh) : u->bleRf; }
static inline unsigned sg_ui_mhz(const sg_ui_t *u)
{
    if (sg_is_wifi(u->kind)) return u->freeMhz ? u->freeMhz : sg_mhz(u->kind, u->wifiCh);
    return sg_mhz(u->kind, u->bleRf);
}
static inline void sg_ui_set_kind(sg_ui_t *u, uint8_t kind)
{
    if (kind >= SG_KINDS) return;
    u->kind = kind;
    u->att = sg_att_max(kind);
}
static inline void sg_ui_set_ch(sg_ui_t *u, uint8_t ch)
{
    if (sg_ch_index(u->kind, ch) < 0) return;
    if (sg_is_wifi(u->kind)) {
        u->wifiCh = ch;
        u->freeMhz = 0;
        u->wifiRate = sg_rate_fit(SG_WIFI, ch, u->wifiRate);
    } else {
        u->bleRf = ch;
    }
}
/* Anywhere in the SDR's ranges (CARRIER, WI-FI PACKETS): onto a Wi-Fi channel when it is one's
 * centre. BT kinds: only a Bluetooth channel's centre. False (nothing changed) when it cannot. */
static inline bool sg_ui_set_mhz(sg_ui_t *u, unsigned mhz)
{
    uint8_t ch = sg_ch_of_mhz(u->kind, mhz);
    if (!sg_is_wifi(u->kind)) {
        if (sg_mhz(u->kind, ch) != mhz) return false;
        u->bleRf = ch;
        return true;
    }
    if (ch) {
        sg_ui_set_ch(u, ch);
        return true;
    }
    if (!sg_mhz_ok(mhz)) return false;
    u->freeMhz = (uint16_t)mhz;
    u->wifiRate = sg_rate_fit_at(SG_WIFI, 0, mhz, u->wifiRate);
    return true;
}
/* MHz on (across the SDR's gap); BT kinds: a Bluetooth channel at a time. */
static inline void sg_ui_tune(sg_ui_t *u, long delta)
{
    if (!sg_is_wifi(u->kind)) return;
    sg_ui_set_mhz(u, sg_free_step(sg_ui_mhz(u), delta));
}
/* CH - / CH +: the next grid channel (off the grid: the nearest one that way). */
static inline void sg_ui_step(sg_ui_t *u, int dir)
{
    if (sg_is_wifi(u->kind) && u->freeMhz) {
        sg_ui_set_ch(u, sg_ch_near(u->freeMhz, dir));
        return;
    }
    sg_ui_set_ch(u, sg_ch_step(u->kind, sg_ui_ch(u), dir));
}
static inline void sg_ui_set_att(sg_ui_t *u, uint8_t att)
{
    if (sg_att_ok(u->kind, att)) u->att = att;
}
/* False (nothing changed) for a rate the kind lacks or the place cannot take. */
static inline bool sg_ui_set_rate(sg_ui_t *u, uint8_t rate)
{
    if (u->kind == SG_WIFI && sg_rate_ok_at(SG_WIFI, sg_ui_ch(u), u->freeMhz, rate)) { u->wifiRate = rate; return true; }
    if (u->kind == SG_BLE && rate < SG_BLE_NRATE) { u->bleRate = rate; return true; }
    return false;
}
/* The waveform's settings; false (nothing changed) for one out of its table. */
static inline bool sg_ui_set_wave(sg_ui_t *u, int v) { if (v < 0 || v >= SG_NWAVE) return false; u->wave = (uint8_t)v; return true; }
static inline bool sg_ui_set_width(sg_ui_t *u, int v) { if (v < 0 || v >= SG_NWIDTH) return false; u->width = (uint8_t)v; return true; }
static inline bool sg_ui_set_period(sg_ui_t *u, int v) { if (v < 0 || v >= SG_NPERIOD) return false; u->period = (uint8_t)v; return true; }
static inline bool sg_ui_set_pduty(sg_ui_t *u, int v) { if (v < 0 || v >= SG_NPDUTY) return false; u->pduty = (uint8_t)v; return true; }
static inline bool sg_ui_set_gap(sg_ui_t *u, int v) { if (v < 0 || v >= SG_NGAP) return false; u->duty = (uint8_t)v; return true; }
static inline bool sg_ui_set_pat(sg_ui_t *u, int v) { if (v < 0 || v >= SG_NPAT) return false; u->pat = (uint8_t)v; return true; }

/* The wish carries only what the kind sends with: a setting that changes nothing on the air leaves
 * it the same (no new number, no fresh start on the C5). */
static inline void sg_ui_wish(const sg_ui_t *u, uint8_t seq, link_siggen_t *w)
{
    memset(w, 0, sizeof(*w));
    w->kind = u->kind;
    w->ch = sg_ui_ch(u);
    w->mhz = sg_is_wifi(u->kind) ? u->freeMhz : 0;
    w->att = u->att;
    w->rate = u->kind == SG_WIFI ? sg_rate_fit_at(SG_WIFI, w->ch, w->mhz, u->wifiRate) : u->kind == SG_BLE ? u->bleRate : 0;
    w->duty = u->kind == SG_WIFI && u->duty < SG_NGAP ? u->duty : 0;
    if (u->kind == SG_CW && u->wave < SG_NWAVE) {
        w->wave = u->wave;
        if (sg_wave_wide(u->wave)) w->width = u->width < SG_NWIDTH ? u->width : 0;
        if (sg_wave_timed(u->wave)) w->period = u->period < SG_NPERIOD ? u->period : 0;
        if (u->wave == SG_WAVE_PULSE) w->duty = u->pduty < SG_NPDUTY ? u->pduty : 0;
    }
    w->pat = u->kind == SG_BLE && u->pat < SG_NPAT ? u->pat : 0;
    w->seq = seq;
}
