/**
 * app_siggen.cpp - SIGGEN: the Recon's C5 as a test signal generator, for testing receivers in a
 * Faraday cage. What it can send is siggen_core.h's: a carrier (steady, or a waveform: pulse, square,
 * sine, sawtooth, triangle, hop) and Wi-Fi test packets at any whole MHz the Recon's SDR receives
 * (2095-2715 and 4730-6000), and
 * Bluetooth LE test packets and carrier on Bluetooth's 40 channels. The C5's scanner sends it from a
 * test mode of its own (sky-spy-c5/src/siggen.c), asked for over the board link (link_proto.h
 * LINK_SCAN_SIGGEN, through the co-scan: c5_coscan.cpp).
 *
 * The screen is pages of big buttons (ui_menu). Page one: SEND (CARRIER, WI-FI PACKETS,
 * BT PACKETS, BT CARRIER), where it sends (its channel's name, FREQ off the channels), the POWER,
 * CH - and CH +, START. Where it sends opens FREQ: -100 -10 -1 +1 +10 +100 MHz (up past 2715 goes on
 * at 4730), then PRESETS and the Wi-Fi, BLE and FPV channels; the Bluetooth kinds pick one of
 * Bluetooth's channels instead. Page two: PRESETS and what the kind sends with: the carrier's WAVE
 * (STEADY, PULSE, SQUARE, SINE, SAWTOOTH, TRIANGLE, HOP) and its WIDTH, DUTY and PERIOD, Wi-Fi's
 * RATE and GAP, BT packets' RATE and PATTERN. While the C5 sends, the header is a red ON AIR bar naming what it sends as the C5
 * reports it, START is a red STOP, and the C5's own lights are red.
 *
 * The least power every time the module opens and whenever the kind changes. It sends only while
 * the module is on the screen: leaving it stops the C5, and so does the S3 going quiet (the C5
 * stops 3 s after the S3's last word). FPV or the SDR switched on from the phone afterwards takes
 * the C5 (the last switched on wins, as between those two); START takes it from them.
 *
 * Console (USB, the phone; each answers OK / ERR and a SIGGEN {...} line):
 *   siggen                           the state
 *   siggen open                      the module on the screen, at the least power
 *   siggen kind carrier|wifi|ble|btcarrier
 *   siggen mhz <MHz>                 carrier, Wi-Fi: 2095-2715 or 4730-6000; BT: a Bluetooth channel's centre
 *   siggen ch <channel>              a Wi-Fi channel number (or its MHz), or BLE's own (37 38 39, 0-36)
 *   siggen preset <name>             BLE 37, WI-FI 6, UNII-3, N41 LOW, FPV 5.8 ... (siggen_core.h)
 *   siggen power max|min|<dB under the most>
 *   siggen rate <1M..54M|MCS0..MCS7> (Wi-Fi) or <1M|2M|S8|S2> (BT packets)
 *   siggen gap 1ms|none|10ms|100ms   Wi-Fi: between 1000-byte frames (duty bursts|full: 1ms|none)
 *   siggen wave steady|pulse|square|sine|sawtooth|triangle|hop               the carrier's waveform,
 *   siggen width <MHz>, period <ms>, duty <% on>                              and its numbers
 *   siggen pattern prbs9|1010|00001111|00111100                              BT packets'
 *   siggen start | stop
 * Every verb but stop opens the module first (so a setting given while it is closed starts from
 * the least power, as a person's does). Over MCP, start is refused unless a person allowed it.
 * The SIGGEN line: {"ev","why","open","want","state","kind","ch","mhz","att","attmax","rate","gap",
 * "wave","width","period","duty","pattern","lo","hi","seq","c5":{"tx","seq","kind","ch","mhz","att",
 * "wave","lo","hi","off","pw","rt","err","sg"}}; lo .. hi: the band a carrier's waveform covers; rt: the
 * C5's longest retune (microseconds).
 */
#include <Arduino.h>
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

#include "app_siggen.h"
#include "apps.h"
#include "c5_coscan.h"
#include "launcher.h"
#include "sdr_link.h"
#include "shell.h"
#include "siggen_core.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */
#include "ms_time.h"

#define SG_START_MS 20000      /* START with nothing on the air this long: the C5 did not start */
#define SG_LIVE_MS  2500       /* the C5's SIGGEN line comes every second: older says nothing */
#define SG_KEEP_MS  1000       /* the wish again this often (the C5 stops 3 s after the last) */
#define SG_STOP_MS  500        /* a stop again this often while the C5 still says it sends */

static sg_ui_t s_ui;
static bool s_uiInit, s_open, s_want;
static uint8_t s_seq, s_sentSeq;
static link_siggen_t s_last;   /* the newest wish; its seq is s_seq */
static uint32_t s_wantMs, s_sentMs, s_stopMs, s_shown;
static bool s_fpvWas, s_sdrWas;

/* What the C5 says: its SIGGEN line, and from its STAT the role and whether it has SIGGEN. */
static struct {
    bool tx;
    uint8_t seq, kind, ch, att, wave;
    unsigned mhz, lo, hi;      /* lo .. hi: what a carrier sweeps or hops over */
    char err[12];
    int off, pw, rt;           /* the library's numbers: the carrier's channel offset, backoff (0.25 dB) / BT level,
                                * the longest retune (us) */
    uint32_t ms;               /* when the line came, 0 never */
} s_c5;
static int s_c5Role = -1, s_c5Sg = -1;   /* sg: 1 the scanner has SIGGEN, 0 an older one, -1 not heard */

static void ui_ready(void)
{
    if (!s_uiInit) {
        sg_ui_init(&s_ui);
        s_uiInit = true;
    }
}

/* The wish as it stands; a changed one gets the next number. */
static void wish(link_siggen_t *w)
{
    ui_ready();
    sg_ui_wish(&s_ui, s_seq, w);
    if (!sg_same(w, &s_last)) {
        w->seq = ++s_seq;
        s_last = *w;
    }
}

/* Ages are signed: a stamp made with | 1 (0 is never) can be a millisecond ahead of now. */
static int32_t age(uint32_t now, uint32_t then) { return (int32_t)(now - then); }
static bool c5_sending(uint32_t now) { return s_c5.ms && s_c5.tx && age(now, s_c5.ms) < SG_LIVE_MS; }

enum { ST_OFF, ST_STARTING, ST_ON, ST_STOPPING };
static int state(uint32_t now)
{
    bool tx = c5_sending(now);
    if (s_want) return tx ? ST_ON : ST_STARTING;
    return tx ? ST_STOPPING : ST_OFF;
}
static const char *state_id(int s)
{
    return s == ST_ON ? "on" : s == ST_STARTING ? "starting" : s == ST_STOPPING ? "stopping" : "off";
}

/* The person's channel number: Wi-Fi's, or BLE's own. */
static int ch_num(uint8_t kind, uint8_t ch) { return sg_is_wifi(kind) ? ch : sg_ble_num(ch); }

/* Where the wish sends: lo .. hi, a carrier's sweep or hop, else the frequency twice. */
static void band_of(const link_siggen_t *w, unsigned *lo, unsigned *hi)
{
    sg_api_t a;
    *lo = *hi = sg_wish_mhz(w);
    if (w->kind == SG_CW && sg_api(w, &a)) {
        *lo = a.lo;
        *hi = a.hi;
    }
}

/* SIGGEN {...}: what the module wants and what the C5 says, on events only (it also goes to the
 * phone over Bluetooth: never on a timer). The waveform's settings are the module's (also those the
 * wish leaves out while they change nothing on the air). */
static void say(const char *ev, const char *why = "")
{
    uint32_t now = millis();
    link_siggen_t w;
    wish(&w);
    unsigned lo, hi;
    band_of(&w, &lo, &hi);
    const bool c5k = s_c5.kind < SG_KINDS;
    Serial.printf("SIGGEN {\"ev\":\"%s\",\"why\":\"%s\",\"open\":%d,\"want\":%d,\"state\":\"%s\",\"kind\":\"%s\",\"ch\":%d,"
                  "\"mhz\":%u,\"att\":%u,\"attmax\":%u,\"rate\":\"%s\",\"gap\":\"%s\",\"wave\":\"%s\",\"width\":%u,"
                  "\"period\":%u,\"duty\":%u,\"pattern\":\"%s\",\"lo\":%u,\"hi\":%u,\"seq\":%u,"
                  "\"c5\":{\"tx\":%d,\"seq\":%u,\"kind\":\"%s\",\"ch\":%d,\"mhz\":%u,\"att\":%u,\"wave\":\"%s\",\"lo\":%u,"
                  "\"hi\":%u,\"off\":%d,\"pw\":%d,\"rt\":%d,\"err\":\"%s\",\"sg\":%d}}\n",
                  ev, why, s_open ? 1 : 0, s_want ? 1 : 0, state_id(state(now)), k_sg_kind_id[w.kind], ch_num(w.kind, w.ch),
                  sg_wish_mhz(&w), w.att, sg_att_max(w.kind), sg_rate_name(w.kind, w.rate),
                  w.kind == SG_WIFI ? k_sg_gap_id[w.duty] : "", w.kind == SG_CW ? k_sg_wave_id[s_ui.wave] : "",
                  k_sg_width_mhz[s_ui.width], k_sg_period_ms[s_ui.period], k_sg_pduty_pct[s_ui.pduty],
                  w.kind == SG_BLE ? k_sg_pat_id[w.pat] : "", lo, hi, w.seq, c5_sending(now) ? 1 : 0, s_c5.seq,
                  c5k ? k_sg_kind_id[s_c5.kind] : "", c5k ? ch_num(s_c5.kind, s_c5.ch) : -1, s_c5.mhz, s_c5.att,
                  c5k && s_c5.kind == SG_CW && s_c5.wave < SG_NWAVE ? k_sg_wave_id[s_c5.wave] : "", s_c5.lo, s_c5.hi, s_c5.off,
                  s_c5.pw, s_c5.rt, s_c5.err, s_c5Sg);
}

/* ----------------------------------------------------------- start, stop */
static void start(void)
{
    if (s_want) return;
    /* the C5 does one thing at a time: SIGGEN takes it from the phone's FPV and SDR */
    if (fpv_stream_on()) {
        fpv_stream_set(false);
        shell_toast("FPV OFF: SIGGEN HAS THE C5", C_CYAN, 2000);
        Serial.println("C5USE {\"use\":\"siggen\",\"off\":\"fpv\"}");
    }
    if (sdr_wanted()) {
        sdr_yield();
        shell_toast("SDR OFF: SIGGEN HAS THE C5", C_CYAN, 2000);
        Serial.println("C5USE {\"use\":\"siggen\",\"off\":\"sdr\"}");
    }
    s_fpvWas = fpv_stream_on();
    s_sdrWas = sdr_wanted();
    s_want = true;
    s_wantMs = millis();
    s_sentMs = 0;
    say("start");
}

/* SIGGEN's two restarts of the C5 (into its test mode, and back to the scanner) are ones the S3
 * asked for: their ROM banners are no reason for the link to change rate (shell.cpp). */
#define SG_HOLD_RATE_MS 4000

static void stop(const char *why, bool failed)
{
    if (!s_want) return;
    s_want = false;
    s_stopMs = millis();
    shell_link_send(LINK_T_SCAN, LINK_SCAN_SIGGEN, 0, nullptr, 0);   /* at once; again while it still sends */
    shell_link_hold_rate(SG_HOLD_RATE_MS);
    if (failed) shell_toast(why, C_RED, 3000);
    say(failed ? "fail" : "stop", why);
}

/* FREQ's title: where it sends. */
static char s_freqTitle[16];
static void freq_title(void) { snprintf(s_freqTitle, sizeof(s_freqTitle), "%u MHZ", sg_ui_mhz(&s_ui)); }

/* A setting changed: on the screen at once, and said on the console while it sends. */
static void changed(void)
{
    freq_title();
    if (s_want) say("set");
}

/* ------------------------------------------------------------ the C5 */
bool siggen_c5_wanted(void) { return s_want; }
bool siggen_open(void) { return s_open; }

bool siggen_c5_sync(int st_role, uint32_t now)
{
    if (!s_want) {
        if (st_role == LINK_ROLE_SIGGEN && age(now, s_stopMs) >= SG_STOP_MS) {
            s_stopMs = now;
            shell_link_send(LINK_T_SCAN, LINK_SCAN_SIGGEN, 0, nullptr, 0);
            shell_link_hold_rate(SG_HOLD_RATE_MS);
        }
        return false;
    }
    link_siggen_t w;
    wish(&w);
    if (w.seq != s_sentSeq || !s_sentMs || age(now, s_sentMs) >= SG_KEEP_MS) {
        shell_link_send(LINK_T_SCAN, LINK_SCAN_SIGGEN, 1, (const uint8_t *)&w, sizeof(w));
        if (st_role != LINK_ROLE_SIGGEN) shell_link_hold_rate(SG_HOLD_RATE_MS);   /* the scanner restarts on it */
        s_sentSeq = w.seq;
        s_sentMs = ms_stamp(now);
    }
    return true;
}

void siggen_c5_line(uint8_t kind, const char *text, int len)
{
    JsonDocument doc;
    if (deserializeJson(doc, text, len)) return;
    if (kind == LINK_LINE_STAT) {
        s_c5Role = doc["role"] | -1;
        s_c5Sg = doc["sg"].is<int>() ? 1 : 0;
        if (s_c5Role != LINK_ROLE_SIGGEN) s_c5.tx = false;          /* the scanner: nothing on the air */
        return;
    }
    if (kind != LINK_LINE_SIGGEN) return;
    bool was = c5_sending(millis());
    unsigned wasMhz = s_c5.mhz;
    uint8_t wasSeq = s_c5.seq;
    s_c5.tx = (doc["tx"] | 0) == 1;
    s_c5.seq = doc["seq"] | 0;
    s_c5.kind = doc["kind"] | 0;
    s_c5.ch = doc["ch"] | 0;
    s_c5.att = doc["att"] | 0;
    s_c5.mhz = doc["mhz"] | 0;
    s_c5.wave = doc["wave"] | 0;
    s_c5.lo = doc["lo"] | s_c5.mhz;
    s_c5.hi = doc["hi"] | s_c5.mhz;
    strlcpy(s_c5.err, doc["err"] | "", sizeof(s_c5.err));
    s_c5.off = doc["off"] | 0;
    s_c5.pw = doc["pw"] | 0;
    s_c5.rt = doc["rt"] | 0;
    s_c5.ms = ms_stamp(millis());
    if (s_c5.tx != was) coscan_batt_quiet();   /* a transmitter on or off: its load is no charger to the battery meter */
    if (s_c5.tx != was || (s_c5.tx && (s_c5.mhz != wasMhz || s_c5.seq != wasSeq))) say(s_c5.tx ? "onair" : "offair");
}

/* ---------------------------------------------------------- the screen */
/* What the C5 says it sends, for the ON AIR bar, as long as fits w pixels: CARRIER 2437 MHZ,
 * SINE 2427-2447 MHZ, WI-FI PACKETS 5180 MHZ ... (" MHZ" dropped, then a shorter name). */
static void on_air_text(char *o, size_t n, int w)
{
    char f[16];
    if (s_c5.kind == SG_CW && s_c5.lo != s_c5.hi) snprintf(f, sizeof(f), "%u-%u", s_c5.lo, s_c5.hi);
    else snprintf(f, sizeof(f), "%u", s_c5.mhz);
    const char *name = s_c5.kind == SG_CW && s_c5.wave != SG_WAVE_STEADY && s_c5.wave < SG_NWAVE ? k_sg_wave_name[s_c5.wave]
                       : s_c5.kind < SG_KINDS                                                     ? k_sg_kind_name[s_c5.kind]
                                                                                                  : "";
    static const char *const k_short[SG_KINDS] = { "CW", "WI-FI", "BLE", "BT CW" };
    for (int t = 0; t < 3; ++t) {
        const char *nm = t < 2 || s_c5.kind >= SG_KINDS || (s_c5.kind == SG_CW && s_c5.wave != SG_WAVE_STEADY) ? name : k_short[s_c5.kind];
        snprintf(o, n, t == 0 ? "%s %s MHZ" : "%s %s", nm, f);
        if (shell_text_w(o, 2) <= w) return;
    }
    snprintf(o, n, "%s", f);
}

/* On the air: the whole header red, at every level, naming what the C5 says it sends. A rounded
 * strip, as every status strip is: the panel's curve at the top, small corners at its foot. */
static void chrome(ui_canvas_t *c, int depth)
{
    int s = state(millis());
    if (s == ST_ON || s == ST_STOPPING) {
        int rr[4];
        ui_corner_radii(0, 0, LCD_W, UI_HDR_H, rr);
        uc_fill(c, 0, 0, LCD_W, UI_HDR_H, C_RED);
        uc_round(c, 0, 0, LCD_W, UI_HDR_H, rr, 1, C_RED, C_RED, C_BLACK);
        int x = UI_SAFE_X;
        if (depth) {
            uc_text(c, x, 4, "<", 2, C_BLACK);
            x += 16;
        }
        uc_text(c, x, 4, "ON AIR", 2, C_BLACK);
        x += shell_text_w("ON AIR", 2) + 12;
        char r[40];
        on_air_text(r, sizeof(r), LCD_W - UI_SAFE_X - x);
        uc_text_r(c, LCD_W - UI_SAFE_X, 4, r, 2, C_BLACK);
    } else if (s == ST_STARTING) {
        uc_text_r(c, LCD_W - UI_SAFE_X, 4, "STARTING", 2, C_YELLOW);
    }
}

/* Lit: the row picked. */
static uint8_t lit(bool on) { return on ? UI_MARK_LIT : UI_MARK_AUTO; }

static void v_send(char *o, size_t n) { snprintf(o, n, "%s", k_sg_kind_name[s_ui.kind]); }
static void v_freq(char *o, size_t n) { snprintf(o, n, "%u MHZ", sg_ui_mhz(&s_ui)); }
static void v_power(char *o, size_t n) { sg_att_text(s_ui.att, o, n); }
static uint8_t rate_now(void)
{
    return s_ui.kind == SG_WIFI ? sg_rate_fit_at(SG_WIFI, sg_ui_ch(&s_ui), s_ui.freeMhz, s_ui.wifiRate) : s_ui.bleRate;
}
static void v_rate(char *o, size_t n) { snprintf(o, n, "%s", sg_rate_name(s_ui.kind, rate_now())); }
static void v_gap(char *o, size_t n) { snprintf(o, n, "%s", k_sg_gap_name[s_ui.duty < SG_NGAP ? s_ui.duty : 0]); }
static void v_wave(char *o, size_t n) { snprintf(o, n, "%s", k_sg_wave_name[s_ui.wave < SG_NWAVE ? s_ui.wave : 0]); }
static void v_width(char *o, size_t n) { snprintf(o, n, "%u MHZ", k_sg_width_mhz[s_ui.width]); }
static void time_text(uint16_t ms, char *o, size_t n) { snprintf(o, n, ms >= 1000 ? "%u S" : "%u MS", ms >= 1000 ? ms / 1000u : ms); }
static void v_period(char *o, size_t n) { time_text(k_sg_period_ms[s_ui.period], o, n); }
static void v_pduty(char *o, size_t n) { snprintf(o, n, "%u%% ON", k_sg_pduty_pct[s_ui.pduty]); }
static void v_pat(char *o, size_t n) { snprintf(o, n, "%s", k_sg_pat_name[s_ui.pat < SG_NPAT ? s_ui.pat : 0]); }
static void v_preset(char *o, size_t n)                     /* the preset it sends at, if any */
{
    o[0] = 0;
    for (int i = 0; i < SG_NPRESET; ++i)
        if (k_sg_presets[i].mhz == sg_ui_mhz(&s_ui)) {
            snprintf(o, n, "%s", k_sg_presets[i].name);
            return;
        }
}
static void v_go(char *o, size_t n)
{
    int s = state(millis());
    snprintf(o, n, "%s", s == ST_ON || s == ST_STOPPING ? "ON AIR" : s == ST_STARTING ? "STARTING" : "");
}

static void a_down(void) { sg_ui_step(&s_ui, -1); changed(); }
static void a_up(void) { sg_ui_step(&s_ui, +1); changed(); }
static void a_go(void)
{
    if (s_want) stop("stopped", false);
    else if (state(millis()) == ST_OFF) start();      /* STOPPING: it is on its way off */
}

/* SEND: the four kinds, the one in use lit. */
static bool d_send(int i, ui_mrow_t *r)
{
    if (i >= SG_KINDS) return false;
    r->label = k_sg_kind_name[i];
    r->action = [] {
        sg_ui_set_kind(&s_ui, (uint8_t)ui_menu_index());   /* the least power */
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.kind);
    return true;
}
static const ui_menu_t k_msend = { "SEND", NULL, 0, NULL, 0, d_send };

/* A picker's row whose value is a frequency: the row made last (its value is read at once). */
static unsigned s_dynMhz;
static void v_dynMhz(char *o, size_t n) { snprintf(o, n, "%u", s_dynMhz); }

/* PRESETS: the ones the kind can send at (the Bluetooth kinds: those on Bluetooth's channels). */
static bool preset_ok(int p)
{
    unsigned f = k_sg_presets[p].mhz;
    if (sg_free_ok(s_ui.kind)) return sg_mhz_ok(f);
    return sg_mhz(s_ui.kind, sg_ch_of_mhz(s_ui.kind, f)) == f;
}
static int preset_at(int i)
{
    int k = -1;
    for (int p = 0; p < SG_NPRESET; ++p)
        if (preset_ok(p) && ++k == i) return p;
    return -1;
}
static bool d_preset(int i, ui_mrow_t *r)
{
    int p = preset_at(i);
    if (p < 0) return false;
    s_dynMhz = k_sg_presets[p].mhz;
    r->label = k_sg_presets[p].name;
    r->value = v_dynMhz;
    r->action = [] {
        int q = preset_at(ui_menu_index());
        if (q >= 0) sg_ui_set_mhz(&s_ui, k_sg_presets[q].mhz);
        changed();
        ui_menu_back();
    };
    r->mark = lit(k_sg_presets[p].mhz == sg_ui_mhz(&s_ui));
    return true;
}
static void o_preset(void)
{
    for (int i = 0; preset_at(i) >= 0; ++i)
        if (k_sg_presets[preset_at(i)].mhz == sg_ui_mhz(&s_ui)) ui_menu_show_row(i);
}
static const ui_menu_t k_mpreset = { "PRESETS", NULL, 0, NULL, 0, d_preset, o_preset, NULL, 8 };

/* WI-FI CH: the Wi-Fi grid in frequency order (the carrier and Wi-Fi packets). */
static bool d_wifich(int i, ui_mrow_t *r)
{
    if (i >= SG_WIFI_NCH) return false;
    static char lab[SG_WIFI_NCH][8];
    uint8_t ch = sg_ch_at(SG_WIFI, i);
    sg_ch_text(SG_WIFI, ch, lab[i], sizeof(lab[i]));
    s_dynMhz = sg_mhz(SG_WIFI, ch);
    r->label = lab[i];
    r->value = v_dynMhz;
    r->action = [] {
        sg_ui_set_ch(&s_ui, sg_ch_at(SG_WIFI, ui_menu_index()));
        changed();
        ui_menu_back();
    };
    r->mark = lit(!s_ui.freeMhz && s_ui.wifiCh == ch);
    return true;
}
static void o_wifich(void)
{
    int i = sg_ch_index(SG_WIFI, s_ui.freeMhz ? sg_ch_near(s_ui.freeMhz, +1) : s_ui.wifiCh);
    ui_menu_show_row(i < 0 ? 0 : i);
}
static const ui_menu_t k_mwifich = { "WI-FI CH", NULL, 0, NULL, 0, d_wifich, o_wifich, NULL, 8 };

/* BLE CH: Bluetooth's 40 channels by frequency, BLE's own numbers. The Bluetooth kinds send on
 * one; the carrier and Wi-Fi packets go to its centre. */
static bool d_blech(int i, ui_mrow_t *r)
{
    if (i >= SG_BLE_NCH) return false;
    static char lab[SG_BLE_NCH][8];
    sg_ch_text(SG_BLE, (uint8_t)i, lab[i], sizeof(lab[i]));
    s_dynMhz = sg_mhz(SG_BLE, (uint8_t)i);
    r->label = lab[i];
    r->value = v_dynMhz;
    r->action = [] {
        sg_ui_set_mhz(&s_ui, sg_mhz(SG_BLE, (uint8_t)ui_menu_index()));
        changed();
        ui_menu_back();
    };
    r->mark = lit(sg_ui_mhz(&s_ui) == s_dynMhz);
    return true;
}
static void o_blech(void)
{
    unsigned f = sg_ui_mhz(&s_ui);
    int i = f >= 2402 && f <= 2480 ? (int)(f - 2402) / 2 : 0;
    ui_menu_show_row(i);
}
static const ui_menu_t k_mblech = { "BLE CH", NULL, 0, NULL, 0, d_blech, o_blech, NULL, 8 };

/* FPV CH: the FPV receiver's 48 channels (R A B E F L), at their nominal MHz. */
#define SG_FPV_NCH 48
static bool d_fpvch(int i, ui_mrow_t *r)
{
    if (i >= SG_FPV_NCH) return false;
    static char lab[SG_FPV_NCH][3];
    link_channel_name((uint8_t)i, lab[i]);
    s_dynMhz = shell_channel_nominal_mhz(i);
    r->label = lab[i];
    r->value = v_dynMhz;
    r->action = [] {
        sg_ui_set_mhz(&s_ui, shell_channel_nominal_mhz(ui_menu_index()));
        changed();
        ui_menu_back();
    };
    r->mark = lit(sg_ui_mhz(&s_ui) == s_dynMhz);
    return true;
}
static void o_fpvch(void)
{
    for (int i = 0; i < SG_FPV_NCH; ++i)
        if (shell_channel_nominal_mhz(i) == sg_ui_mhz(&s_ui)) {
            ui_menu_show_row(i);
            return;
        }
}
static const ui_menu_t k_mfpvch = { "FPV CH", NULL, 0, NULL, 0, d_fpvch, o_fpvch, NULL, 8 };

/* FREQ (the carrier, Wi-Fi packets): -100 .. +100 MHz, each with where it goes; then the presets
 * and the channels. Its title is where it sends. */
static const long k_tune[6] = { -100, -10, -1, +1, +10, +100 };
static bool d_freq(int i, ui_mrow_t *r)
{
    static const char *const k_lab[6] = { "-100", "-10", "-1", "+1", "+10", "+100" };
    if (i < 6) {
        s_dynMhz = sg_free_step(sg_ui_mhz(&s_ui), k_tune[i]);
        r->label = k_lab[i];
        r->value = v_dynMhz;
        r->action = [] {
            sg_ui_tune(&s_ui, k_tune[ui_menu_index()]);
            changed();
            ui_menu_header();                                  /* the title: the new frequency */
        };
        return true;
    }
    switch (i) {
    case 6: r->label = "PRESETS"; r->value = v_preset; r->sub = &k_mpreset; return true;
    case 7: r->label = "WI-FI CH"; r->sub = &k_mwifich; return true;
    case 8: r->label = "BLE CH"; r->sub = &k_mblech; return true;
    case 9: r->label = "FPV CH"; r->sub = &k_mfpvch; return true;
    }
    return false;
}
static void o_freq(void) { freq_title(); }
static const ui_menu_t k_mfreq = { s_freqTitle, NULL, 0, NULL, 0, d_freq, o_freq };

/* POWER: MAX down to the kind's least; BT packets with their nominal dBm. */
static uint8_t s_dynAtt;
static void v_bleDbm(char *o, size_t n)
{
    int dbm = (int)(15 - s_dynAtt / 3 - 8) * 3;              /* about (level - 8) x 3 dBm */
    snprintf(o, n, dbm ? "%+d DBM" : "%d DBM", dbm);
}
static bool d_power(int i, ui_mrow_t *r)
{
    if (i >= sg_natt(s_ui.kind)) return false;
    static char lab[16][8];
    uint8_t att = sg_att_at(s_ui.kind, i);
    sg_att_text(att, lab[i], sizeof(lab[i]));
    s_dynAtt = att;
    r->label = lab[i];
    r->value = s_ui.kind == SG_BLE ? v_bleDbm : NULL;
    r->action = [] {
        sg_ui_set_att(&s_ui, sg_att_at(s_ui.kind, ui_menu_index()));
        changed();
        ui_menu_back();
    };
    r->mark = lit(att == s_ui.att);
    return true;
}
static void o_power(void) { ui_menu_show_row(s_ui.att / sg_att_step(s_ui.kind)); }
static const ui_menu_t k_mpower = { "POWER", NULL, 0, NULL, 0, d_power, o_power, NULL, 8 };

/* RATE: what the kind sends at, where it sends; Wi-Fi's standard under each. */
static int rate_at(int i)
{
    int k = -1;
    for (int r = 0; r < sg_nrate(s_ui.kind); ++r)
        if ((s_ui.kind != SG_WIFI || sg_rate_ok_at(SG_WIFI, sg_ui_ch(&s_ui), s_ui.freeMhz, (uint8_t)r)) && ++k == i) return r;
    return -1;
}
static int s_dynRate;
static void v_rateStd(char *o, size_t n)
{
    if (s_ui.kind == SG_WIFI) {
        const sg_rate_t &k = k_sg_wifi_rate[s_dynRate];
        snprintf(o, n, "%s", k.dsss ? "11B" : k.phy >= 0x10 ? "11N" : sg_ui_mhz(&s_ui) >= SG_PHY_5G_MHZ ? "11A" : "11G");
    } else {
        snprintf(o, n, "%s", s_dynRate >= 2 ? "CODED" : "LE");
    }
}
static bool d_rate(int i, ui_mrow_t *r)
{
    int rate = rate_at(i);
    if (rate < 0) return false;
    s_dynRate = rate;
    r->label = sg_rate_name(s_ui.kind, (uint8_t)rate);
    r->value = v_rateStd;
    r->action = [] {
        sg_ui_set_rate(&s_ui, (uint8_t)rate_at(ui_menu_index()));
        changed();
        ui_menu_back();
    };
    r->mark = lit(rate == rate_now());
    return true;
}
static void o_rate(void)
{
    for (int i = 0; rate_at(i) >= 0; ++i)
        if (rate_at(i) == rate_now()) ui_menu_show_row(i);
}
static const ui_menu_t k_mrate = { "RATE", NULL, 0, NULL, 0, d_rate, o_rate, NULL, 8 };

/* The small pickers: the waveform and its settings, Wi-Fi's gap, BT packets' pattern. */
static bool d_wave(int i, ui_mrow_t *r)
{
    if (i >= SG_NWAVE) return false;
    r->label = k_sg_wave_name[i];
    r->action = [] {
        sg_ui_set_wave(&s_ui, ui_menu_index());
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.wave);
    return true;
}
static const ui_menu_t k_mwave = { "WAVE", NULL, 0, NULL, 0, d_wave, NULL, NULL, 8 };

static bool d_width(int i, ui_mrow_t *r)
{
    if (i >= SG_NWIDTH) return false;
    static char lab[SG_NWIDTH][8];
    snprintf(lab[i], sizeof(lab[i]), "%u MHZ", k_sg_width_mhz[i]);
    r->label = lab[i];
    r->action = [] {
        sg_ui_set_width(&s_ui, ui_menu_index());
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.width);
    return true;
}
static const ui_menu_t k_mwidth = { "WIDTH", NULL, 0, NULL, 0, d_width, NULL, NULL, 8 };

static bool d_pduty(int i, ui_mrow_t *r)
{
    if (i >= SG_NPDUTY) return false;
    static char lab[SG_NPDUTY][8];
    snprintf(lab[i], sizeof(lab[i]), "%u%%", k_sg_pduty_pct[i]);
    r->label = lab[i];
    r->action = [] {
        sg_ui_set_pduty(&s_ui, ui_menu_index());
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.pduty);
    return true;
}
static const ui_menu_t k_mpduty = { "DUTY", NULL, 0, NULL, 0, d_pduty };

static bool d_period(int i, ui_mrow_t *r)
{
    if (i >= SG_NPERIOD) return false;
    static char lab[SG_NPERIOD][8];
    time_text(k_sg_period_ms[i], lab[i], sizeof(lab[i]));
    r->label = lab[i];
    r->action = [] {
        sg_ui_set_period(&s_ui, ui_menu_index());
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.period);
    return true;
}
static const ui_menu_t k_mperiod = { "PERIOD", NULL, 0, NULL, 0, d_period, NULL, NULL, 8 };

static bool d_gap(int i, ui_mrow_t *r)
{
    if (i >= SG_NGAP) return false;
    r->label = k_sg_gap_name[i];
    r->action = [] {
        sg_ui_set_gap(&s_ui, ui_menu_index());
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.duty);
    return true;
}
static const ui_menu_t k_mgap = { "GAP", NULL, 0, NULL, 0, d_gap };

static bool d_pat(int i, ui_mrow_t *r)
{
    if (i >= SG_NPAT) return false;
    r->label = k_sg_pat_name[i];
    r->action = [] {
        sg_ui_set_pat(&s_ui, ui_menu_index());
        changed();
        ui_menu_back();
    };
    r->mark = lit(i == s_ui.pat);
    return true;
}
static const ui_menu_t k_mpat = { "PATTERN", NULL, 0, NULL, 0, d_pat };

/* Page two: PRESETS and what the kind sends with (the waveform's settings only where it uses them). */
enum { P_PRESETS, P_WAVE, P_WIDTH, P_PDUTY, P_PERIOD, P_RATE, P_GAP, P_PAT };
static int page_two(int *ids)
{
    int n = 0;
    ids[n++] = P_PRESETS;
    switch (s_ui.kind) {
    case SG_CW:
        ids[n++] = P_WAVE;
        if (sg_wave_wide(s_ui.wave)) ids[n++] = P_WIDTH;
        if (s_ui.wave == SG_WAVE_PULSE) ids[n++] = P_PDUTY;
        if (sg_wave_timed(s_ui.wave)) ids[n++] = P_PERIOD;
        break;
    case SG_WIFI: ids[n++] = P_RATE; ids[n++] = P_GAP; break;
    case SG_BLE: ids[n++] = P_RATE; ids[n++] = P_PAT; break;
    }
    return n;
}

/* The module's pages: SEND, where, POWER / CH -, CH +, START; then page two. */
static bool d_root(int i, ui_mrow_t *r)
{
    static char chLab[12];
    switch (i) {
    case 0: r->label = "SEND"; r->value = v_send; r->sub = &k_msend; return true;
    case 1:
        if (sg_ui_ch(&s_ui) || !sg_is_wifi(s_ui.kind)) sg_ch_text(s_ui.kind, sg_ui_ch(&s_ui), chLab, sizeof(chLab));
        else snprintf(chLab, sizeof(chLab), "FREQ");
        r->label = chLab;
        r->value = v_freq;
        r->sub = sg_is_wifi(s_ui.kind) ? &k_mfreq : &k_mblech;
        return true;
    case 2: r->label = "POWER"; r->value = v_power; r->sub = &k_mpower; return true;
    case 3: r->label = "CH -"; r->action = a_down; return true;
    case 4: r->label = "CH +"; r->action = a_up; return true;
    case 5: {
        int s = state(millis());
        r->label = s == ST_OFF ? "START" : s == ST_STOPPING ? "STOPPING" : "STOP";
        r->value = v_go;
        r->action = a_go;
        r->mark = s == ST_ON || s == ST_STOPPING ? UI_MARK_ALERT : s == ST_STARTING ? UI_MARK_WAIT : UI_MARK_AUTO;
        return true;
    }
    }
    int ids[8], n = page_two(ids), j = i - 6;
    if (j < 0 || j >= n) return false;
    switch (ids[j]) {
    case P_PRESETS: r->label = "PRESETS"; r->value = v_preset; r->sub = &k_mpreset; break;
    case P_WAVE: r->label = "WAVE"; r->value = v_wave; r->sub = &k_mwave; break;
    case P_WIDTH: r->label = "WIDTH"; r->value = v_width; r->sub = &k_mwidth; break;
    case P_PDUTY: r->label = "DUTY"; r->value = v_pduty; r->sub = &k_mpduty; break;
    case P_PERIOD: r->label = "PERIOD"; r->value = v_period; r->sub = &k_mperiod; break;
    case P_RATE: r->label = "RATE"; r->value = v_rate; r->sub = &k_mrate; break;
    case P_GAP: r->label = "GAP"; r->value = v_gap; r->sub = &k_mgap; break;
    case P_PAT: r->label = "PATTERN"; r->value = v_pat; r->sub = &k_mpat; break;
    }
    return true;
}
static const ui_menu_t k_mroot = { "SIGGEN", NULL, 0, NULL, 0, d_root, NULL, NULL, 0, chrome };

/* ----------------------------------------------------------------- app */
static void sg_enter(void)
{
    if (s_open) {                          /* drawn again (a theme, the PIN box, the tile again) */
        ui_menu_draw();
        return;
    }
    ui_ready();
    s_open = true;
    sg_ui_open(&s_ui);                     /* the least power, every time */
    freq_title();
    s_shown = 0;
    ui_menu_open(&k_mroot);
}

static void sg_exit(void)
{
    s_open = false;
    stop("closed", false);                 /* it sends only while the module is on the screen */
}

static void sg_tick(void)
{
    uint32_t now = millis();
    if (s_want) {
        const bool fpv = fpv_stream_on(), sdr = sdr_wanted();
        if ((fpv && !s_fpvWas) || (sdr && !s_sdrWas)) {          /* switched on after START: theirs now */
            Serial.printf("C5USE {\"use\":\"%s\",\"off\":\"siggen\"}\n", fpv && !s_fpvWas ? "fpv" : "sdr");
            stop(fpv && !s_fpvWas ? "SIGGEN OFF: FPV HAS THE C5" : "SIGGEN OFF: THE SDR HAS THE C5", true);
        } else if (s_c5.ms && !s_c5.tx && s_c5.seq == s_seq && s_c5.err[0]) {
            char t[40];
            snprintf(t, sizeof(t), "SIGGEN REFUSED: %s", s_c5.err);
            for (char *p = t; *p; ++p) *p = (char)toupper((unsigned char)*p);
            stop(t, true);
        } else if (s_c5Sg == 0 && s_c5Role >= 0 && age(now, s_wantMs) > 3000) {
            stop("UPDATE THE C5: ITS SCANNER HAS NO SIGGEN", true);
        } else if (!c5_sending(now) && age(now, s_wantMs) > SG_START_MS) {
            stop("SIGGEN: THE C5 DID NOT START", true);
        }
        s_fpvWas = fpv;
        s_sdrWas = sdr;
    }
    /* the header follows what is on the air */
    uint32_t h = (uint32_t)state(now) + 1u +
                 (c5_sending(now) ? (s_c5.mhz << 4) + ((uint32_t)s_c5.kind << 20) + ((uint32_t)s_c5.wave << 23) +
                                        (s_c5.lo << 9) + (s_c5.hi << 15)
                                  : 0u);
    if (h != s_shown) {
        s_shown = h;
        ui_menu_header();
    }
    ui_menu_tick();
}

static bool sg_touch(touch_event_t ev, int x, int y) { return ui_menu_touch(ev, x, y); }
static bool sg_button(int btn, bool long_press)
{
    (void)long_press;
    return ui_menu_button(btn);
}

/* Back one level: a submenu to its menu; the root is SIGGEN's top. */
static bool sg_back(void)
{
    if (ui_menu_depth() == 0) return false;
    ui_menu_back();
    return true;
}

const App k_app_siggen = { "SIGGEN", sg_enter, sg_exit, sg_tick, sg_touch, sg_button, false, false, NULL, sg_back };

/* -------------------------------------------------------------- console */
/* The presets' names, for an ERR that lists them. */
static void preset_names(char *o, size_t n)
{
    size_t k = 0;
    o[0] = 0;
    for (int i = 0; i < SG_NPRESET && k + 1 < n; ++i) {
        int w = snprintf(o + k, n - k, "%s%s", i ? ", " : "", k_sg_presets[i].name);
        if (w < 0) break;
        k += (size_t)w;
    }
}

bool siggen_console(const String &verb, const String &rest)
{
    if (verb != "siggen") return false;
    String a = rest, b;
    a.trim();
    int sp = a.indexOf(' ');
    if (sp >= 0) {
        b = a.substring(sp + 1);
        a = a.substring(0, sp);
        b.trim();
    }
    a.toLowerCase();
    static const char k_usage[] =
        "ERR usage: siggen [open|start|stop|kind carrier|wifi|ble|btcarrier|mhz <MHz>|ch <channel>|preset <name>|"
        "power max|min|<dB under>|rate <rate>|gap 1ms|none|10ms|100ms|wave steady|pulse|square|sine|sawtooth|triangle|hop|"
        "width <MHz>|period <ms>|duty <% on>|pattern prbs9|1010|00001111|00111100]";
    if (!a.length()) {
        say("state");
        return true;
    }
    if (a == "stop") {
        stop("stopped", false);
        Serial.println("OK siggen stop");
        say("state");
        return true;
    }
    static const char *const k_verbs[] = { "open",  "start", "kind", "mhz",   "ch",     "preset", "power", "rate", "gap",
                                           "duty",  "wave",  "width", "span", "period", "time",   "pattern" };
    bool known = false;
    for (const char *k : k_verbs) known |= a == k;
    if (!known) {
        Serial.println(k_usage);
        return true;
    }
    if (!s_open) shell_launch(APP_IDX_siggen);     /* on the screen first: the least power */
    ui_ready();
    const char *v = b.c_str();
    const bool cw = s_ui.kind == SG_CW;
    char err[320] = "";
    if (a == "kind") {
        int k = sg_parse_kind(v);
        if (k < 0) snprintf(err, sizeof(err), "ERR siggen kind: carrier, wifi, ble or btcarrier");
        else sg_ui_set_kind(&s_ui, (uint8_t)k);
    } else if (a == "mhz") {
        long m;
        if (!sg_num(v, &m, "mhz") || m < 0 || !sg_ui_set_mhz(&s_ui, (unsigned)m))
            snprintf(err, sizeof(err), sg_free_ok(s_ui.kind) ? "ERR siggen mhz: %s is not in 2095-2715 or 4730-6000"
                                                             : "ERR siggen mhz: %s is not a Bluetooth channel's centre (2402-2480, every 2 MHz)",
                     v);
    } else if (a == "ch") {
        uint8_t ch;
        if (!sg_parse_ch(s_ui.kind, v, &ch))
            snprintf(err, sizeof(err), "ERR siggen ch: %s is not on the %s channel grid", v, sg_is_wifi(s_ui.kind) ? "Wi-Fi" : "BLE");
        else sg_ui_set_ch(&s_ui, ch);
    } else if (a == "preset") {
        int p = sg_preset_find(v);
        if (p < 0) {
            char names[260];
            preset_names(names, sizeof(names));
            snprintf(err, sizeof(err), "ERR siggen preset: one of %s", names);
        } else if (!sg_ui_set_mhz(&s_ui, k_sg_presets[p].mhz)) {
            snprintf(err, sizeof(err), "ERR siggen preset: %s (%u MHz) is not on Bluetooth's channels", k_sg_presets[p].name,
                     k_sg_presets[p].mhz);
        }
    } else if (a == "power") {
        uint8_t att;
        if (!sg_parse_att(s_ui.kind, v, &att))
            snprintf(err, sizeof(err), "ERR siggen power: max, min or 0-%u dB under the most", sg_att_max(s_ui.kind));
        else sg_ui_set_att(&s_ui, att);
    } else if (a == "rate") {
        int r = sg_parse_rate(s_ui.kind, v);
        if (r < 0 || !sg_ui_set_rate(&s_ui, (uint8_t)r))
            snprintf(err, sizeof(err), "ERR siggen rate: %s is not a rate %s sends here", v, k_sg_kind_id[s_ui.kind]);
    } else if (a == "duty" && cw) {                 /* the carrier's pulse: its on share */
        if (!sg_ui_set_pduty(&s_ui, sg_parse_pduty(v)))
            snprintf(err, sizeof(err), "ERR siggen duty: 10, 25, 50, 75 or 90 (%% on), the carrier's pulse");
    } else if (a == "gap" || a == "duty") {         /* Wi-Fi's (duty bursts|full: the old words) */
        int g = sg_parse_gap(v);
        if (s_ui.kind != SG_WIFI || g < 0) snprintf(err, sizeof(err), "ERR siggen gap: 1ms, none, 10ms or 100ms, Wi-Fi packets only");
        else sg_ui_set_gap(&s_ui, g);
    } else if (a == "wave") {
        if (!cw || !sg_ui_set_wave(&s_ui, sg_parse_wave(v)))
            snprintf(err, sizeof(err), "ERR siggen wave: steady, pulse, square, sine, sawtooth, triangle or hop, the carrier only");
    } else if (a == "width" || a == "span") {
        if (!cw || !sg_ui_set_width(&s_ui, sg_parse_width(v)))
            snprintf(err, sizeof(err), "ERR siggen width: 2, 4, 10, 20, 40, 80 or 160 MHz, the carrier only");
    } else if (a == "period" || a == "time") {
        if (!cw || !sg_ui_set_period(&s_ui, sg_parse_period(v)))
            snprintf(err, sizeof(err), "ERR siggen period: 20, 50, 100, 200, 500, 1000, 2000 or 5000 ms, the carrier only");
    } else if (a == "pattern") {
        if (s_ui.kind != SG_BLE || !sg_ui_set_pat(&s_ui, sg_parse_pat(v)))
            snprintf(err, sizeof(err), "ERR siggen pattern: prbs9, 1010, 00001111 or 00111100, BT packets only");
    } else if (a == "start") {
        start();
    }
    if (err[0]) {
        Serial.println(err);
        return true;
    }
    if (a != "open" && a != "start") changed();
    ui_menu_draw();                                 /* the screen shows what the console set */
    Serial.printf("OK siggen %s%s%s\n", a.c_str(), b.length() ? " " : "", b.c_str());
    say("state");
    return true;
}
