/**
 * fox_probe.cpp - Foxhunter's probe hunt on the board (fox_probe.h): the probe requests for the
 * hunted name from wherever they are heard, each counted once a device every 2 s as a FOXPROBE
 * line, a reading of Foxhunter's signal and one on the fox track; the FOX line's three keys; the
 * channel to listen on. The Recon and the OUI SPY both build it.
 */
#include "fox_probe.h"

#include <Arduino.h>
#include <string.h>

#include "fox_track.h"
#include "probe_gate.h"
#include "rb_ble.h"
#include "rb_out_redirect.h"   /* last: Serial = USB + the Bluetooth console */

/* Foxhunter's (blue_modes mode_foxhunter.cpp), weak: an image without it links. */
extern bool fox_running(void) __attribute__((weak));
extern void fox_target(char out[18]) __attribute__((weak));
extern size_t fox_probe(uint8_t out[32]) __attribute__((weak));
extern bool fox_probe_feed(int rssi) __attribute__((weak));

#define HOLD_N 16              /* devices held back at once (the hunted name's alone): a slot a device */

/* the shell loop's own */
static fp_name_t s_name;       /* the name hunted, as Foxhunter last said (n 0: none) */
static char s_pmac[18];        /* the last request counted: its sender */
static uint32_t s_pms;         /* ... when (0 none yet) */
static uint8_t s_ch;           /* ... its channel */
static ProbeHold s_hold[HOLD_N];   /* the board's own 2 s hold (probe_gate.h ph_held) */

/* the Wi-Fi task's look (fox_probe_wants): a copy under s_mux */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static fp_name_t s_seen;
static volatile uint8_t s_seenN;

/* The name as Foxhunter has it now; a new one (or none) starts the hunt's own state over. */
static void name_sync(void)
{
    fp_name_t now;
    memset(&now, 0, sizeof now);
    if (fox_running && fox_probe && fox_running()) {
        size_t n = fox_probe(now.b);
        now.n = (uint8_t)(n <= FP_NAME_MAX ? n : 0);
    }
    if (fp_same(&now, &s_name)) return;
    s_name = now;
    s_pmac[0] = 0;
    s_pms = 0;
    s_ch = 0;
    memset(s_hold, 0, sizeof s_hold);
    portENTER_CRITICAL(&s_mux);
    s_seen = now;
    s_seenN = now.n;
    portEXIT_CRITICAL(&s_mux);
}

void fox_probe_service(void) { name_sync(); }

bool fox_probe_on(void)
{
    name_sync();
    return s_name.n > 0;
}

bool fox_probe_name(fp_name_t *out)
{
    name_sync();
    if (out) *out = s_name;
    return s_name.n > 0;
}

void fox_probe_last(char pmac[18], long *pago)
{
    name_sync();
    strlcpy(pmac, s_pms ? s_pmac : "", 18);
    *pago = s_pms ? (long)(millis() - s_pms) : -1L;
}

bool fox_probe_wants(const uint8_t *ssid, size_t n)
{
    if (!s_seenN || n != s_seenN) return false;   /* no hunt, or another length: no look under the lock */
    portENTER_CRITICAL(&s_mux);
    bool m = fp_match(&s_seen, ssid, n);
    portEXIT_CRITICAL(&s_mux);
    return m;
}

uint8_t fox_probe_lock_ch(void)
{
    name_sync();
    if (!s_name.n || !s_pms || millis() - s_pms >= FP_LOCK_MS) return 0;
    return s_ch;
}

void fox_hunt_id(char out[18])
{
    out[0] = 0;
    if (!fox_running || !fox_running()) return;
    name_sync();
    if (s_name.n) fp_key(&s_name, out);
    else if (fox_target) fox_target(out);
}

bool fox_probe_heard(const uint8_t sa[6], const uint8_t *ssid, size_t n, int rssi, unsigned ch, bool held)
{
    if (!sa) return false;
    name_sync();
    if (!fp_match(&s_name, ssid, n)) return false;
    uint32_t now = millis();
    if (!held && ph_held(s_hold, HOLD_N, pg_key(sa, ssid, n), now)) return false;   /* a burst's repeat */
    if (rssi >= 0) rssi = -1;                     /* never a reading of 0 dBm or more */
    if (rssi < -127) rssi = -127;
    snprintf(s_pmac, sizeof s_pmac, "%02X:%02X:%02X:%02X:%02X:%02X", sa[0], sa[1], sa[2], sa[3], sa[4], sa[5]);
    s_pms = now ? now : 1;
    s_ch = (uint8_t)(ch < 256 ? ch : 0);
    /* every one on USB; over Bluetooth while the link keeps up (less than PG_NEW_QUEUED bytes waiting
     * for the phone, as the probe gate's first asks): a crowd asking for one name never holds up
     * the live lines there (the readings below are kept whatever goes) */
    char line[FP_LINE_MAX];
    int k = fp_fmt_probe(line, sizeof line, &s_name, sa, rssi, ch);
    if (k > 0 && rb_ble_queued() < PG_NEW_QUEUED) Serial.write((const uint8_t *)line, (size_t)k);
    else if (k > 0) rb_out_usb_line("", line, (size_t)k - 1);   /* its "\n" is the USB line's own */
    if (fox_probe_feed) fox_probe_feed(rssi);     /* Foxhunter's signal: the beeps, the sweep, the FOX line */
    fox_track_feed(FT_PROBE, rssi);               /* the fox track: src "probe" */
    return true;
}
