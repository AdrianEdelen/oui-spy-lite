// test/host/back_walk: stand-ins for the C5's radios as the screens read them: the FPV receiver (what
// the link last said), SDR, ROTOR MIC, TALK and PCAP. The c_* knobs pick a state (world.cpp); the SDR's
// watch goes on and off as the board's does. Weak: a file built later that defines one wins.
#include "shell.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "link_proto.h"
#include "sdr_link.h"
#include "sdr_proto.h"
#include "sdr_bands.h"
#include "mic.h"
#include "talk.h"
#include "talk_core.h"
#include "rb_capture.h"
#include <Arduino.h>

extern uint32_t g_ms;

#define W __attribute__((weak))

// ------------------------------------------------------------------ the FPV receiver (shell.cpp's)
W uint8_t shell_picture_mode(void)
{
    return shell_have_info ? (uint8_t)((shell_info[LINK_INFO_FLAGS] >> LINK_F_MODE_SHIFT) & 3u) : LINK_MODE_AUTO;
}
W int shell_tuned_channel(void) { return shell_have_info && shell_info[LINK_INFO_CHANNEL] < 48 ? shell_info[LINK_INFO_CHANNEL] : -1; }
W unsigned shell_info_mhz(void)
{
    return shell_have_info ? (unsigned)(shell_info[LINK_INFO_MHZ] | (shell_info[LINK_INFO_MHZ + 1] << 8)) : 0u;
}
W void shell_channel_text(char *out, size_t n)
{
    char name[3];
    link_channel_name(shell_have_info ? shell_info[LINK_INFO_CHANNEL] : 0xffu, name);
    snprintf(out, n, "%s %u", name, shell_info_mhz());
}
W unsigned shell_channel_nominal_mhz(int idx)
{
    static const uint16_t k_mhz[48] = {
        5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917, 5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725,
        5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866, 5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945,
        5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880, 5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621,
    };
    return idx >= 0 && idx < 48 ? k_mhz[idx] : 0;
}

// The receiver tuned to channel ch, with or without video.
void c_fpv_info(int ch, bool video)
{
    shell_have_info = true;
    memset(shell_info, 0, LINK_INFO_LEN);
    shell_info[LINK_INFO_VERSION] = LINK_VERSION;
    shell_info[LINK_INFO_ROWS] = video ? 168 : 0;
    shell_info[LINK_INFO_FLAGS] = LINK_F_PAL | LINK_F_SMOOTHING | (video ? LINK_F_VIDEO : 0);
    unsigned mhz = shell_channel_nominal_mhz(ch);
    shell_info[LINK_INFO_MHZ] = mhz & 0xff;
    shell_info[LINK_INFO_MHZ + 1] = mhz >> 8;
    shell_info[LINK_INFO_GAIN] = 12;
    shell_info[LINK_INFO_ERROR] = video ? LINK_E_NONE : LINK_E_NO_HSYNC;
    shell_info[LINK_INFO_CHANNEL] = (uint8_t)ch;
    shell_info[LINK_INFO_POWER] = video ? 34 : 9;
    shell_info_ms = g_ms;
    shell_last_good_ms = g_ms;
}

// ------------------------------------------------------------------ SDR
int c_sdr_phase = SDRP_RUN;
bool c_sdr_watch, c_sdr_watch_live, c_sdr_yield, c_sdr_card = true, c_sdr_sweep, c_sdr_marks = true;
int c_sdr_band = -1, c_sdr_chan;          // -1: MANUAL
unsigned c_sdr_mhz = 5790;
uint8_t c_sdr_rate;
static uint32_t s_line;

int c_sdr_src = SDR_SRC_C5;                // the receiver: the C5, or a Pluto as it is sold opened up
int sdr_source(void) { return c_sdr_src; }
void sdr_set_source(int src) { c_sdr_src = src; }
const sdr_recv_t *sdr_receiver(void) { return c_sdr_src == SDR_SRC_PLUTO ? &k_sdr_pluto : &k_sdr_c5; }
sdr_phase_t sdr_phase(void) { return (sdr_phase_t)c_sdr_phase; }
sdr_phase_t sdr_c5_phase(void) { return c_sdr_src == SDR_SRC_PLUTO ? SDRP_OFF : (sdr_phase_t)c_sdr_phase; }
const char *sdr_phase_help(void)
{
    return c_sdr_phase == SDRP_PLUG ? "DATA PORT (SLAVE) TO THE DISPLAY'S USB-C, A CHARGER TO THE OTHER. READY IN 30 SECONDS" : "";
}
const char *sdr_phase_text(void)
{
    switch (c_sdr_phase) {
    case SDRP_PLUG: return "NO PLUTO YET";
    case SDRP_NOIMAGE: return "ESP-SDR IS NOT ON THE C5";
    case SDRP_INSTALL: return "SENDING ESP-SDR TO THE C5";
    case SDRP_BOOT: return "BOOTING THE C5 INTO ESP-SDR";
    case SDRP_FIND: return "LOOKING FOR ESP-SDR";
    case SDRP_RUN: return "RECEIVING";
    case SDRP_USB: return "RECEIVER ON THE C5'S USB";
    case SDRP_FAIL: return "FAILED";
    }
    return "OFF";
}
const char *sdr_error(void) { return "the c5 did not answer after its restart into esp-sdr"; }
bool sdr_streaming(void) { return c_sdr_phase == SDRP_RUN; }
bool sdr_card_has(bool) { return c_sdr_card; }
int sdr_install_pct(void) { return 42; }
bool sdr_yielded(void) { return c_sdr_yield; }
int sdr_slot(void) { return c_sdr_phase == SDRP_NOIMAGE ? -1 : 2; }
int sdr_band(void) { return c_sdr_band < 0 ? sdr_band_manual() : c_sdr_band; }
int sdr_chan(void) { return c_sdr_chan; }
unsigned sdr_mhz(void) { return c_sdr_mhz; }
uint8_t sdr_rate(void) { return c_sdr_rate; }
uint16_t sdr_bins(void) { return 1024; }
int sdr_gain(void) { return -1; }
int sdr_gain_max(void) { return 64; }
bool sdr_det_max(void) { return false; }
bool sdr_hold(void) { return true; }
bool sdr_usb(void) { return c_sdr_phase == SDRP_USB; }
int sdr_wf_speed(void) { return 10; }
uint32_t sdr_rate_hz(unsigned code)
{
    static const uint32_t k_hz[6] = { 80000000u, 40000000u, 20000000u, 10000000u, 8000000u, 4000000u };
    return code < 6 ? k_hz[code] : 0u;
}
uint32_t sdr_span_hz(void) { return sdr_recv_span(sdr_receiver(), c_sdr_rate) * 1000000u; }
unsigned sdr_center_mhz(void) { return c_sdr_mhz; }
unsigned sdr_fps(void) { return 24; }
uint8_t sdr_floor(void) { return 70; }
int sdr_hz_col(double f0, double fs, unsigned n, double hz)
{
    double c = (hz - (f0 - fs / 2.0)) * (double)n / fs;
    if (c < 0 || c >= (double)n) return -1;
    return (int)c;
}
// A spectrum: the floor with its noise, a Wi-Fi channel, an FPV carrier and its sidebands.
static int spec_at(int i, int age)
{
    double f0 = c_sdr_mhz * 1e6, fs = sdr_span_hz();
    double mhz = (f0 - fs / 2 + (i + 0.5) * fs / SDR_COLS) / 1e6;
    unsigned r = (unsigned)(i * 2654435761u ^ (age + 7) * 40503u);
    int v = 70 + (int)(r % 9) - 4;
    double d = mhz - 5785.0;                         // Wi-Fi 157, 20 MHz wide, bursty
    if (fabs(d) < 9.0 && ((age / 3) % 2 == 0)) v += 30 - (int)(fabs(d) * 1.5);
    d = mhz - 5769.0;                                // FPV R4, a carrier with a rounded top
    if (fabs(d) < 6.0) v += (int)(62 * cos(d / 6.0 * 1.5708));
    d = mhz - 5812.0;                                // a weaker narrow one
    if (fabs(d) < 1.0 && age % 7 < 4) v += 26;
    return v < 0 ? 0 : v > 255 ? 255 : v;
}
bool sdr_columns(uint8_t *spec, uint8_t *peak, int cols)
{
    if (c_sdr_phase != SDRP_RUN && !c_sdr_watch) return false;
    for (int i = 0; i < cols; ++i) {
        spec[i] = (uint8_t)spec_at(i, 0);
        if (peak) peak[i] = (uint8_t)(spec[i] + 6 + (i % 5));
    }
    return true;
}
uint32_t sdr_line_seq(void) { return ++s_line / 4; }
int sdr_wf_rows(void) { return SDR_WF_ROWS; }
const uint8_t *sdr_wf_row(int age)
{
    static uint8_t rows[SDR_WF_ROWS][SDR_COLS];
    static unsigned made_for;
    unsigned key = c_sdr_mhz * 8 + c_sdr_rate + 1;
    if (made_for != key) {
        for (int a = 0; a < SDR_WF_ROWS; ++a)
            for (int i = 0; i < SDR_COLS; ++i) rows[a][i] = (uint8_t)spec_at(i, a);
        made_for = key;
    }
    return age >= 0 && age < SDR_WF_ROWS ? rows[age] : nullptr;
}
uint8_t sdr_wf_row_floor(int) { return 70; }
int sdr_marks_now(const sdr_mark_t **out)
{
    static sdr_mark_t m[3];
    m[0] = { SDR_MARK_FPV, 5769, "R4", 31, 12 };
    m[1] = { SDR_MARK_WIFI, 5785, "157", 15, 20 };
    m[2] = { SDR_MARK_FPV, 5812, "", 13, 2 };
    *out = m;
    return c_sdr_marks && c_sdr_src == SDR_SRC_C5 ? 3 : 0;   // the Pluto's signals go unnamed
}
const char *sdr_mark_kind_name(char k)
{
    return k == SDR_MARK_FPV ? "FPV" : k == SDR_MARK_CELL ? "CELL" : k == SDR_MARK_WIFI ? "WIFI" : k == SDR_MARK_BLE ? "BLE" : "?";
}
bool sdr_watching(void) { return c_sdr_watch; }
bool sdr_watch(const char *) { return c_sdr_watch = true; }
void sdr_watch_stop(void) { c_sdr_watch = false; }
/* The SDR screen's console lines (app_sdr.cpp cmd): its watch on and off, as sdr_link.cpp takes them. */
bool sdr_console_quiet(const String &rest)
{
    String r = rest;
    r.trim();
    if (r == "watch off" || r == "watch stop") c_sdr_watch = false;
    else if (r.startsWith("watch ")) c_sdr_watch = true;
    return true;
}
const char *sdr_watch_name(void) { return "R4"; }
uint32_t sdr_watch_age_ms(void) { return c_sdr_watch_live ? 3000 : 2000; }
bool sdr_sweeping(void) { return c_sdr_sweep; }
bool sdr_sweep_step(unsigned *lo, unsigned *hi)
{
    if (!c_sdr_sweep) return false;
    *lo = c_sdr_mhz - 10;
    *hi = c_sdr_mhz + 10;
    return true;
}
uint32_t sdr_sweep_pass_ms(void) { return 2400; }

// ------------------------------------------------------------------ ROTOR MIC
int c_mic_state = MIC_RUN;
bool c_mic_rotor = true, c_mic_held, c_mic_stuck, c_mic_clip;
mic_state_t mic_state(void) { return (mic_state_t)c_mic_state; }
const char *mic_error(void) { return c_mic_state == MIC_FAIL ? "i2s pdm rx: no clock on d0" : ""; }
uint32_t mic_rate(void) { return MIC_RATE; }
float mic_bin_hz(void) { return (float)MIC_RATE / MIC_FFT_N; }
uint32_t mic_rows(void) { return c_mic_state == MIC_RUN ? 400 : 0; }
uint32_t mic_session(void) { return 1; }
bool mic_held(void) { return c_mic_held; }
bool mic_stuck(void) { return c_mic_stuck; }
bool mic_clipping(void) { return c_mic_clip; }
float mic_level_db(void) { return -38.0f; }
const uint8_t *mic_row(uint32_t r, uint8_t *floor)
{
    static uint8_t row[MIC_BINS];
    float bh = mic_bin_hz();
    for (int i = 0; i < MIC_BINS; ++i) {
        unsigned q = (unsigned)(i * 2654435761u ^ (r + 3) * 40503u);
        int v = 120 + (int)(q % 10) - (i > 300 ? 10 : 0);
        float hz = i * bh;
        for (int h = 1; h <= 6; ++h)                      // a rotor's comb, 180 Hz blade pass
            if (fabsf(hz - 180.0f * h) < bh * 1.2f) v += 50 - 6 * h;
        if (r % 20 < 8 && hz > 900 && hz < 2400) v += 22; // a voice now and then
        row[i] = (uint8_t)(v > 255 ? 255 : v);
    }
    if (floor) *floor = 120;
    return row;
}
int mic_scope(int16_t *out, int n)
{
    for (int i = 0; i < n; ++i)
        out[i] = (int16_t)(900.0f * sinf(i * 2.0f * 3.14159f * 180.0f / MIC_RATE) + 300.0f * sinf(i * 2.0f * 3.14159f * 540.0f / MIC_RATE));
    return n;
}
bool mic_rotor_now(mic_rotor_mark_t *out)
{
    memset(out, 0, sizeof *out);
    if (!c_mic_rotor || c_mic_state != MIC_RUN) return false;
    out->on = true;
    out->hz = 180.0f;
    out->hmask = 0x3f;
    out->rise = 14.0f;
    return true;
}

// ------------------------------------------------------------------ TALK
int c_talk_state = TALK_IDLE;
bool c_talk_refused, c_talk_mesh = true, c_talk_sealed = true, c_talk_chirp = true, c_talk_muted;
int c_talk_radio = 1;
uint8_t c_talk_freq;
int talk_state(void) { return c_talk_state; }
bool talk_refused(void) { return c_talk_refused; }
void talk_peer(char out[7]) { strcpy(out, "1A2B3C"); }
uint8_t talk_channel(void) { return c_talk_freq ? c_talk_freq : 4; }
uint16_t talk_mhz(void) { return (uint16_t)(2407 + 5 * talk_channel()); }
int talk_radio(void) { return c_talk_radio; }
bool talk_sealed(void) { return c_talk_sealed; }
uint32_t talk_over_ms(void) { return 3400; }
bool talk_mesh_up(void) { return c_talk_mesh; }
uint32_t talk_ago_ms(void) { return 12000; }
bool talk_muted(void) { return c_talk_muted; }
bool talk_chirp(void) { return c_talk_chirp; }
void talk_set_chirp(bool on) { c_talk_chirp = on; }
bool c_talk_voice = true, c_talk_app;     /* VOICE on its screen; an app plays what is heard */
bool talk_voice(void) { return c_talk_voice; }
void talk_set_voice(bool on) { c_talk_voice = on; }
bool talk_app_plays(void) { return c_talk_app; }
uint8_t talk_freq(void) { return c_talk_freq; }
bool talk_set_freq(uint8_t f)
{
    c_talk_freq = f;
    return true;
}
bool talk_tx_from_app(void) { return false; }
int8_t talk_rssi(void) { return c_talk_state == TALK_RX ? -61 : 0; }
int talk_rf(int8_t *rssi, uint8_t *sent, int n)
{
    for (int k = 0; k < n; ++k) {
        bool on = c_talk_state == TALK_RX ? k < 18 : c_talk_state == TALK_TX ? false : (k > 6 && k < 14);
        rssi[k] = on ? (int8_t)(-60 - k) : (int8_t)-128;
        sent[k] = c_talk_state == TALK_TX && k < 16;
    }
    return n;
}

// ------------------------------------------------------------------ PCAP
bool c_cap_on = true;
int c_cap_rows = 8;
bool rb_cap_on(void) { return c_cap_on; }
void rb_cap_set(bool on) { c_cap_on = on; }
const RbCapCfg &rb_cap_cfg(void)
{
    static RbCapCfg c = { 0x0f, 0, 7, 250 };
    return c;
}
uint32_t rb_cap_seq(void) { return (uint32_t)c_cap_rows; }
const char *rb_cap_file(void) { return "/pcap/cap-0007.pcapng"; }
bool c_cap_long = false;                 // the longest texts and counts a row and the strip can get
void rb_cap_counts(uint32_t tot[4], uint32_t last[4])
{
    static const uint32_t t[4] = { 18342, 2210, 96, 40211 }, l[4] = { 41, 6, 0, 88 };
    static const uint32_t tl[4] = { 99999, 123456, 7, 5432100 }, ll[4] = { 1234, 87, 0, 2345 };
    for (int i = 0; i < 4; ++i) {
        tot[i] = c_cap_rows ? (c_cap_long ? tl[i] : t[i]) : 0;
        last[i] = c_cap_rows && c_cap_on ? (c_cap_long ? ll[i] : l[i]) : 0;
    }
}
bool rb_cap_row(int i, RbCapRow *o)
{
    static const RbCapRow k[] = {
        { 3, 37, -61, 37, 0, "adv", "C4:7A:91:0E:22:5B", "FLIPPER ZERO" },
        { 0, 6, -48, 264, 0, "beacon", "3C:52:82:17:A9:F0", "HOME-NET-5F2A" },
        { 0, 11, -73, 112, 0, "probe-req", "DA:A1:19:62:4C:03", "STARBUCKS WIFI" },
        { 1, 149, -67, 1514, 0, "data", "74:83:C2:5E:10:9B", "" },
        { 3, 37, -80, 31, 0, "adv", "6E:0F:33:A8:D2:41", "" },
        { 2, 15, -55, 42, 0, "data", "PAN 1A62", "" },
        { 0, 1, -70, 88, 0, "probe-resp", "F0:9F:C2:33:01:7E", "AXON-BODY-3-X2" },
        { 3, 37, -66, 31, 0, "adv", "E2:11:56:0A:9C:77", "TILE" },
    };
    static const RbCapRow kl[] = {
        { 1, 165, -101, 1514, 0, "reassoc-resp", "74:83:C2:5E:10:9B", "LINKSYS-EXTENDER-SETUP-ROOM-12AB" },
        { 0, 13, -90, 312, 0, "action-noack", "DA:A1:19:62:4C:03", "XFINITYWIFI GUEST" },
        { 2, 26, -88, 127, 0, "multipurpose", "00:12:4B:00:1A:62", "" },
    };
    if (c_cap_long) {
        if (i < 0 || i >= c_cap_rows || i >= (int)(sizeof kl / sizeof kl[0])) return false;
        *o = kl[i];
        return true;
    }
    if (i < 0 || i >= c_cap_rows || i >= (int)(sizeof k / sizeof k[0])) return false;
    *o = k[i];
    return true;
}

bool sdr_cell_begin(void) { return true; }
void sdr_cell_end(void) {}
int sdr_cell_poll(unsigned,int,int*,int*,int*) { return 0; }
void sdr_retry(void) {}
