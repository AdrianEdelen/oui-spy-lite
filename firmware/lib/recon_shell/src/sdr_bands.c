/**
 * sdr_bands.c - the SDR's presets. See sdr_bands.h.
 *
 * Rate codes (ESP-SDR): 0 = 80, 1 = 40, 2 = 20, 3 = 10, 4 = 8, 5 = 4 MS/s. A band's view is
 * 80 MS/s (the C5's analog filter is at most about 48 MHz wide, so its edges read low); a Wi-Fi
 * channel 20 MS/s, a Bluetooth channel 4 MS/s, an analog FPV channel or a band slice 40 MS/s. Hopping and bursty links
 * (ELRS, DJI, Wi-Fi as a band) use the max detector, so a short burst is not averaged away. On a
 * PlutoSDR the same codes are its own spans, about the same: 56, 40, 20, 10, 5, 3.
 */
#include "sdr_bands.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const sdr_chan_t k_wifi24[] = {
    { "1", 2412 }, { "2", 2417 }, { "3", 2422 }, { "4", 2427 }, { "5", 2432 }, { "6", 2437 }, { "7", 2442 },
    { "8", 2447 }, { "9", 2452 }, { "10", 2457 }, { "11", 2462 }, { "12", 2467 }, { "13", 2472 }, { "14", 2484 },
};
static const sdr_chan_t k_unii1[] = { { "36", 5180 }, { "40", 5200 }, { "44", 5220 }, { "48", 5240 } };
static const sdr_chan_t k_unii2a[] = { { "52", 5260 }, { "56", 5280 }, { "60", 5300 }, { "64", 5320 } };
static const sdr_chan_t k_unii2c[] = {
    { "100", 5500 }, { "104", 5520 }, { "108", 5540 }, { "112", 5560 }, { "116", 5580 }, { "120", 5600 },
    { "124", 5620 }, { "128", 5640 }, { "132", 5660 }, { "136", 5680 }, { "140", 5700 }, { "144", 5720 },
};
static const sdr_chan_t k_unii3[] = { { "149", 5745 }, { "153", 5765 }, { "157", 5785 }, { "161", 5805 }, { "165", 5825 } };
/* UNII-4 (Wi-Fi 169 to 177, and C-V2X above it to 5925) and the bottom of Wi-Fi 6E (UNII-5's first
 * channels; 6E's channel 1 is 5955 MHz) */
static const sdr_chan_t k_unii4[] = { { "169", 5845 }, { "173", 5865 }, { "177", 5885 }, { "V2X", 5910 } };
static const sdr_chan_t k_6e[] = { { "6E1", 5955 }, { "6E5", 5975 }, { "6E9", 5995 } };
/* The FPV bands as the C5VRX receiver tunes them (shell.cpp shell_channel_nominal_mhz). */
static const sdr_chan_t k_fpv_r[] = { { "R1", 5658 }, { "R2", 5695 }, { "R3", 5732 }, { "R4", 5769 },
                                      { "R5", 5806 }, { "R6", 5843 }, { "R7", 5880 }, { "R8", 5917 } };
static const sdr_chan_t k_fpv_a[] = { { "A1", 5865 }, { "A2", 5845 }, { "A3", 5825 }, { "A4", 5805 },
                                      { "A5", 5785 }, { "A6", 5765 }, { "A7", 5745 }, { "A8", 5725 } };
static const sdr_chan_t k_fpv_b[] = { { "B1", 5733 }, { "B2", 5752 }, { "B3", 5771 }, { "B4", 5790 },
                                      { "B5", 5809 }, { "B6", 5828 }, { "B7", 5847 }, { "B8", 5866 } };
static const sdr_chan_t k_fpv_e[] = { { "E1", 5705 }, { "E2", 5685 }, { "E3", 5665 }, { "E4", 5645 },
                                      { "E5", 5885 }, { "E6", 5905 }, { "E7", 5925 }, { "E8", 5945 } };
static const sdr_chan_t k_fpv_f[] = { { "F1", 5740 }, { "F2", 5760 }, { "F3", 5780 }, { "F4", 5800 },
                                      { "F5", 5820 }, { "F6", 5840 }, { "F7", 5860 }, { "F8", 5880 } };
static const sdr_chan_t k_fpv_l[] = { { "L1", 5362 }, { "L2", 5399 }, { "L3", 5436 }, { "L4", 5473 },
                                      { "L5", 5510 }, { "L6", 5547 }, { "L7", 5584 }, { "L8", 5621 } };
/* Bluetooth LE's 40 channels by frequency, named by their index (37, 38 and 39 advertise). */
static const sdr_chan_t k_ble[] = {
    { "37", 2402 }, { "0", 2404 }, { "1", 2406 }, { "2", 2408 }, { "3", 2410 }, { "4", 2412 }, { "5", 2414 }, { "6", 2416 },
    { "7", 2418 }, { "8", 2420 }, { "9", 2422 }, { "10", 2424 }, { "38", 2426 }, { "11", 2428 }, { "12", 2430 }, { "13", 2432 },
    { "14", 2434 }, { "15", 2436 }, { "16", 2438 }, { "17", 2440 }, { "18", 2442 }, { "19", 2444 }, { "20", 2446 }, { "21", 2448 },
    { "22", 2450 }, { "23", 2452 }, { "24", 2454 }, { "25", 2456 }, { "26", 2458 }, { "27", 2460 }, { "28", 2462 }, { "29", 2464 },
    { "30", 2466 }, { "31", 2468 }, { "32", 2470 }, { "33", 2472 }, { "34", 2474 }, { "35", 2476 }, { "36", 2478 }, { "39", 2480 },
};
/* Slices of the hopping links' bands at 40 MS/s. */
static const sdr_chan_t k_elrs24[] = { { "LO", 2420 }, { "HI", 2460 } };
static const sdr_chan_t k_dji24[] = { { "LO", 2422 }, { "HI", 2462 } };
static const sdr_chan_t k_dji58[] = { { "LO", 5745 }, { "MID", 5785 }, { "HI", 5825 } };

#define N(a) (uint8_t)(sizeof(a) / sizeof(a[0]))

/* A band's index is kept in NVS: new ones go to the end. */
static const sdr_band_t k_bands[] = {
    /* id         name          view MHz rate bins det  ch rate, bins  channels  (sweep lo, hi) */
    { "wifi24", "WI-FI 2.4", 2442, 0, 1024, 1, 2, 512, k_wifi24, N(k_wifi24) },
    { "ble", "BLE", 2440, 0, 1024, 1, 5, 512, k_ble, N(k_ble) },
    { "unii1", "UNII-1", 5210, 0, 1024, 1, 2, 512, k_unii1, N(k_unii1) },
    { "unii2a", "UNII-2A", 5290, 0, 1024, 1, 2, 512, k_unii2a, N(k_unii2a) },
    { "unii2c", "UNII-2C", 5610, 0, 1024, 1, 2, 512, k_unii2c, N(k_unii2c) },
    { "unii3", "UNII-3", 5785, 0, 1024, 1, 2, 512, k_unii3, N(k_unii3) },
    /* the sweeps: 5 GHz Wi-Fi from UNII-1 to UNII-3 (the max detector: bursts), and the 5.8 GHz FPV
     * bands, E4 5645 to E8 5945 (the mean: FPV is told apart by its shape, sdr_marks.h) */
    { "wifi5", "5G WI-FI", 5500, 0, 1024, 1, 2, 512, NULL, 0, 5150, 5850 },
    { "mon58", "5.8 FPV SCAN", 5795, 0, 1024, 0, 1, 512, NULL, 0, 5640, 5950, 20, 1, SDR_ONLY_C5 },
    { "fpvr", "FPV R", 5788, 0, 1024, 0, 1, 512, k_fpv_r, N(k_fpv_r) },
    { "fpva", "FPV A", 5795, 0, 1024, 0, 1, 512, k_fpv_a, N(k_fpv_a) },
    { "fpvb", "FPV B", 5800, 0, 1024, 0, 1, 512, k_fpv_b, N(k_fpv_b) },
    { "fpve", "FPV E", 5795, 0, 1024, 0, 1, 512, k_fpv_e, N(k_fpv_e) },
    { "fpvf", "FPV F", 5810, 0, 1024, 0, 1, 512, k_fpv_f, N(k_fpv_f) },
    { "fpvl", "FPV L", 5492, 0, 1024, 0, 1, 512, k_fpv_l, N(k_fpv_l) },
    { "elrs24", "ELRS 2.4", 2440, 0, 1024, 1, 1, 512, k_elrs24, N(k_elrs24) },
    { "dji24", "DJI 2.4", 2442, 0, 1024, 1, 1, 512, k_dji24, N(k_dji24) },
    { "dji58", "DJI 5.8", 5785, 0, 1024, 1, 1, 512, k_dji58, N(k_dji58) },
    { "unii4", "UNII-4 V2X", 5885, 0, 1024, 1, 2, 512, k_unii4, N(k_unii4) },
    { "wifi6e", "6E LOW", 5975, 0, 1024, 1, 2, 512, k_6e, N(k_6e) },
    /* the cellular bands the C5 hears, as sweeps (mean detector: a carrier is steady) */
    { "cell21", "CELL 2.1 B1/66", 2155, 0, 1024, 0, 2, 512, NULL, 0, 2110, 2200 },
    { "cell23", "CELL 2.3 B40", 2350, 0, 1024, 0, 2, 512, NULL, 0, 2300, 2400 },
    { "cell25", "CELL 2.5 N41", 2593, 0, 1024, 0, 2, 512, NULL, 0, 2496, 2690 },
    { "ps49", "4.9 PUBLIC SAFETY", 4965, 0, 1024, 1, 2, 512, NULL, 0 },
    /* each range whole, as a sweep */
    { "all24", "ALL 2.4 GHZ", 2405, 0, 1024, 1, 2, 512, NULL, 0, SDR_RX_24_LO, SDR_RX_24_HI, 0, 0, SDR_ONLY_C5 },
    { "all5", "ALL 5 GHZ", 5365, 0, 1024, 0, 2, 512, NULL, 0, SDR_RX_5_LO, SDR_RX_5_HI, 0, 0, SDR_ONLY_C5 },
    { SDR_BAND_MANUAL_ID, "MANUAL", 2442, 2, 512, 0, 2, 512, NULL, 0 },
    /* a PlutoSDR's alone: what the C5 does not hear. The narrow ones (voice, remote controls) at 2048
     * bins, 10 to 20 kHz each; the rest as sweeps, so a unit with a narrow filter covers them too */
    { "fm", "FM RADIO", 98, 2, 2048, 0, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "air", "AIRBAND", 127, 2, 2048, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "vhf", "VHF 136-174", 155, 1, 2048, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "m315", "315 KEYFOBS", 315, 5, 1024, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "m433", "433 MHZ", 434, 4, 1024, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "uhf", "UHF 450-512", 481, 0, 1024, 1, 5, 1024, NULL, 0, 450, 512, 0, 0, SDR_ONLY_PLUTO },
    { "ps700", "700 SAFETY", 772, 3, 2048, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "ps800", "800 SAFETY", 860, 2, 2048, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "m868", "868 MHZ", 866, 3, 1024, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "m915", "915 MHZ", 915, 1, 1024, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "adsb", "ADS-B 1090", 1090, 4, 1024, 1, 5, 1024, NULL, 0, 0, 0, 0, 0, SDR_ONLY_PLUTO },
    { "fpv13", "1.2/1.3 FPV", 1220, 0, 1024, 0, 2, 512, NULL, 0, 1060, 1380, 0, 0, SDR_ONLY_PLUTO },
    { "fpv33", "3.3 FPV", 3320, 0, 1024, 0, 2, 512, NULL, 0, 3150, 3490, 0, 0, SDR_ONLY_PLUTO },
    { "cell6", "CELL 600-900", 790, 0, 1024, 0, 2, 512, NULL, 0, 615, 965, 0, 0, SDR_ONLY_PLUTO },
    { "cell18", "CELL 1.8-2.2", 2000, 0, 1024, 0, 2, 512, NULL, 0, 1800, 2200, 0, 0, SDR_ONLY_PLUTO },
    { "cell35", "CELL 3.3-4.2", 3750, 0, 1024, 0, 2, 512, NULL, 0, 3300, 4200, 0, 0, SDR_ONLY_PLUTO },
    { "low", "UNDER 1 GHZ", 535, 0, 1024, 1, 2, 512, NULL, 0, 70, 1000, 0, 0, SDR_ONLY_PLUTO },
    { "mid", "1 TO 3 GHZ", 2000, 0, 1024, 1, 2, 512, NULL, 0, 1000, 3000, 0, 0, SDR_ONLY_PLUTO },
    { "high", "OVER 3 GHZ", 4500, 0, 1024, 1, 2, 512, NULL, 0, 3000, 6000, 0, 0, SDR_ONLY_PLUTO },
};

int sdr_band_count(void) { return (int)(sizeof(k_bands) / sizeof(k_bands[0])); }

const sdr_band_t *sdr_band_at(int i) { return i >= 0 && i < sdr_band_count() ? &k_bands[i] : NULL; }

int sdr_band_manual(void)
{
    static int at;                              /* never 0: the first is Wi-Fi's */
    if (!at)
        for (int i = 0; i < sdr_band_count(); ++i)
            if (!strcmp(k_bands[i].id, SDR_BAND_MANUAL_ID)) at = i;
    return at;
}

bool sdr_band_is_sweep(int b)
{
    const sdr_band_t *band = sdr_band_at(b);
    return band && band->hi > band->lo;
}

static int eq_nocase(const char *a, const char *b)
{
    for (; *a && *b; ++a, ++b)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

int sdr_band_find(const char *id)
{
    if (!id || !*id) return -1;
    for (int i = 0; i < sdr_band_count(); ++i)
        if (eq_nocase(k_bands[i].id, id)) return i;
    char *e;
    long n = strtol(id, &e, 10);
    if (!*e && n >= 0 && n < sdr_band_count()) return (int)n;
    return -1;
}

bool sdr_band_tune(int b, int ch, unsigned *mhz, unsigned *rate, unsigned *bins)
{
    const sdr_band_t *band = sdr_band_at(b);
    if (!band || ch < 0 || ch > band->nch) return false;
    if (ch == 0) {
        *mhz = band->mhz;
        *rate = band->rate;
        *bins = band->bins;
    } else {
        *mhz = band->ch[ch - 1].mhz;
        *rate = band->ch_rate;
        *bins = band->ch_bins;
    }
    return true;
}

const char *sdr_band_ch_name(int b, int ch)
{
    const sdr_band_t *band = sdr_band_at(b);
    if (!band || ch <= 0 || ch > band->nch) return "ALL";
    return band->ch[ch - 1].name;
}

int sdr_band_ch_find(int b, const char *name)
{
    const sdr_band_t *band = sdr_band_at(b);
    if (!band || !name) return -1;
    if (eq_nocase(name, "all") || eq_nocase(name, "0")) return 0;
    for (int i = 0; i < band->nch; ++i)
        if (eq_nocase(band->ch[i].name, name)) return i + 1;
    return -1;
}

bool sdr_mhz_lockable(unsigned mhz)
{
    return (mhz >= SDR_RX_24_LO && mhz <= SDR_RX_24_HI) || (mhz >= SDR_RX_5_LO && mhz <= SDR_RX_5_HI);
}

bool sdr_rx_range(unsigned mhz, unsigned *lo, unsigned *hi)
{
    /* the nearest range: the gap's middle splits them */
    const bool low = mhz < (SDR_RX_24_HI + SDR_RX_5_LO) / 2;
    if (lo) *lo = low ? SDR_RX_24_LO : SDR_RX_5_LO;
    if (hi) *hi = low ? SDR_RX_24_HI : SDR_RX_5_HI;
    return sdr_mhz_lockable(mhz);
}

unsigned sdr_rx_clamp(unsigned mhz)
{
    unsigned lo, hi;
    sdr_rx_range(mhz, &lo, &hi);
    return mhz < lo ? lo : mhz > hi ? hi : mhz;
}

#define RX_GAP ((double)(SDR_RX_5_LO - SDR_RX_24_HI))

double sdr_rx_axis(double mhz)
{
    if (mhz <= SDR_RX_24_HI) return mhz < SDR_RX_24_LO ? SDR_RX_24_LO : mhz;
    if (mhz < SDR_RX_5_LO) return SDR_RX_24_HI;
    return (mhz > SDR_RX_5_HI ? SDR_RX_5_HI : mhz) - RX_GAP;
}

double sdr_rx_from_axis(double v)
{
    double mhz = v <= SDR_RX_24_HI ? v : v + RX_GAP;
    return mhz < SDR_RX_24_LO ? SDR_RX_24_LO : mhz > SDR_RX_5_HI ? SDR_RX_5_HI : mhz;
}

/* ------------------------------------------------------------------ the receivers */
const sdr_recv_t k_sdr_c5 = { SDR_SRC_C5, 80, SDR_RX_24_LO, SDR_RX_5_HI };
const sdr_recv_t k_sdr_pluto = { SDR_SRC_PLUTO, 56, 70, 6000 };

static const char *const k_src[SDR_SRCS] = { "c5", "pluto" };
const char *sdr_src_id(int src) { return src >= 0 && src < SDR_SRCS ? k_src[src] : ""; }

int sdr_src_find(const char *id)
{
    for (int i = 0; i < SDR_SRCS; ++i)
        if (id && eq_nocase(id, k_src[i])) return i;
    return -1;
}

bool sdr_recv_hears(const sdr_recv_t *r, unsigned mhz)
{
    return r->src == SDR_SRC_C5 ? sdr_mhz_lockable(mhz) : mhz >= r->lo && mhz <= r->hi;
}

unsigned sdr_recv_clamp(const sdr_recv_t *r, unsigned mhz)
{
    if (r->src == SDR_SRC_C5) return sdr_rx_clamp(mhz);
    return mhz < r->lo ? r->lo : mhz > r->hi ? r->hi : mhz;
}

static double inside(const sdr_recv_t *r, double mhz) { return mhz < r->lo ? r->lo : mhz > r->hi ? r->hi : mhz; }
double sdr_recv_axis(const sdr_recv_t *r, double mhz) { return r->src == SDR_SRC_C5 ? sdr_rx_axis(mhz) : inside(r, mhz); }
double sdr_recv_from_axis(const sdr_recv_t *r, double v) { return r->src == SDR_SRC_C5 ? sdr_rx_from_axis(v) : inside(r, v); }
double sdr_recv_axis_lo(const sdr_recv_t *r) { return sdr_recv_axis(r, r->lo); }
double sdr_recv_axis_hi(const sdr_recv_t *r) { return sdr_recv_axis(r, r->hi); }

static const uint8_t k_span[SDR_SRCS][SDR_CODES] = { { 80, 40, 20, 10, 8, 4 }, { 56, 40, 20, 10, 5, 3 } };

unsigned sdr_recv_code(const sdr_recv_t *r, unsigned code)
{
    if (code >= SDR_CODES) code = SDR_CODES - 1;
    while (code < SDR_CODES - 1 && k_span[r->src][code] > r->wide) ++code;
    return code;
}

unsigned sdr_recv_span(const sdr_recv_t *r, unsigned code)
{
    return code < SDR_CODES ? k_span[r->src][sdr_recv_code(r, code)] : 0;
}

unsigned sdr_recv_code_near(const sdr_recv_t *r, unsigned mhz)
{
    unsigned best = sdr_recv_code(r, 0);
    for (unsigned c = best + 1; c < SDR_CODES; ++c) {
        const unsigned a = sdr_recv_span(r, c), b = sdr_recv_span(r, best);
        if (abs((int)a - (int)mhz) < abs((int)b - (int)mhz)) best = c;
    }
    return best;
}

bool sdr_recv_band(const sdr_recv_t *r, int b)
{
    const sdr_band_t *k = sdr_band_at(b);
    if (!k || (k->only && k->only != (r->src == SDR_SRC_C5 ? SDR_ONLY_C5 : SDR_ONLY_PLUTO))) return false;
    if (b == sdr_band_manual() || r->src == SDR_SRC_C5) return true;
    return k->hi > k->lo ? k->lo < r->hi && k->hi > r->lo : sdr_recv_hears(r, k->mhz);
}

int sdr_recv_band_at(const sdr_recv_t *r, int k)
{
    if (k < 0) return -1;
    for (int own = r->src != SDR_SRC_C5; own >= 0; --own)          /* a Pluto's own, then the shared ones */
        for (int i = 0; i < sdr_band_count(); ++i) {
            if (i == sdr_band_manual() || !sdr_recv_band(r, i)) continue;
            if (r->src != SDR_SRC_C5 && (k_bands[i].only != 0) != own) continue;
            if (!k--) return i;
        }
    return k ? -1 : sdr_band_manual();
}

bool sdr_recv_sweep(const sdr_recv_t *r, int b, unsigned *lo, unsigned *hi, unsigned *span, unsigned *take)
{
    const sdr_band_t *k = sdr_band_at(b);
    if (!sdr_recv_band(r, b) || k->hi <= k->lo) return false;
    *lo = k->lo > r->lo ? k->lo : r->lo;
    *hi = k->hi < r->hi ? k->hi : r->hi;
    *span = sdr_recv_span(r, 0);
    /* the C5: the middle half of its 80. A Pluto: five sevenths, 40 of its 56 */
    *take = r->src == SDR_SRC_C5 ? *span / 2 : *span * 5 / 7 & ~1u;
    return *hi > *lo;
}

unsigned sdr_recv_mhz(const sdr_recv_t *r, int b)
{
    const sdr_band_t *k = sdr_band_at(b);
    unsigned lo, hi, span, take;
    if (!k) return 0;
    if (sdr_recv_sweep(r, b, &lo, &hi, &span, &take) && (lo != k->lo || hi != k->hi)) return (lo + hi) / 2;
    return k->mhz;
}

/* ------------------------------------------------------------------ cellular */
static const sdr_cell_t k_cell[] = {
    /* a PlutoSDR's: the downlinks under the C5's reach, and the 3.5 GHz TDD bands between its ranges */
    { "B71", 617, 652 },        /* the US */
    { "B12", 729, 746 },        /* the US */
    { "B13", 746, 756 },        /* the US */
    { "B14", 758, 768 },        /* the US: first responders */
    { "B20", 791, 821 },        /* Europe */
    { "B5", 869, 894 },         /* the Americas, Asia */
    { "B8", 925, 960 },         /* Europe, Asia */
    { "B3", 1805, 1880 },       /* Europe, Asia */
    { "B2", 1930, 1995 },       /* the Americas (B25 to 1995) */
    { "n77", 3300, 4200 },      /* TDD 5G: n78 (3300-3800) and the US C-band (3700-3980) sit inside it */
    { "B48", 3550, 3700 },      /* TDD: the US's shared band, inside n77 */
    /* the C5's too */
    { "B1/66", 2110, 2200 },    /* the 2.1 GHz downlinks: B1 2110-2170 (most of the world), B4 / B66 2110-2200 (the Americas) */
    { "B30", 2350, 2360 },      /* WCS downlink (the US) */
    { "B40", 2300, 2400 },      /* TDD (Asia, Europe, Australia) */
    { "n41", 2496, 2690 },      /* TDD, LTE B41 and 5G n41 (the US, China, Japan); B38 and B7's downlink sit inside it */
    { "n79", 4400, 5000 },      /* TDD 5G (Japan, China); the C5 hears it from 4730 */
};

int sdr_cell_bands(const sdr_cell_t **out)
{
    if (out) *out = k_cell;
    return (int)(sizeof(k_cell) / sizeof(k_cell[0]));
}

const sdr_cell_t *sdr_cell_at(double mhz)
{
    const sdr_cell_t *best = NULL;
    for (unsigned i = 0; i < sizeof(k_cell) / sizeof(k_cell[0]); ++i) {
        const sdr_cell_t *c = &k_cell[i];
        if (mhz < c->lo || mhz > c->hi) continue;
        if (!best || c->hi - c->lo < best->hi - best->lo) best = c;
    }
    return best;
}
