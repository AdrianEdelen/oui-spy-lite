#pragma once
/**
 * fox_probe.h - Foxhunter's probe hunt on the board (fox_probe.cpp; its plain C is
 * fox_probe_core.h): the device that sends Wi-Fi probe requests for one network, hunted by the name
 * it asks for, whatever address it uses. Built for the Recon and the OUI SPY
 * (lib/recon_shell/headless.py). The name itself is Foxhunter's (rb_modectl.h fox_probe,
 * fox_set_probe: `fox target probe <ssid>` / `probehex <hex>`, mode_ctl.cpp).
 *
 * The probe requests come from where they are heard, each handed over in the shell loop:
 *   the Recon    its C5 scanner's PROBE packets (c5_coscan.cpp on_probe), already held back by the
 *                C5 to one a device and network every 2 s; an older scanner image that sends none
 *                names a device in its survey alone (DEV lines: once a minute, with the first
 *                network it heard the device ask for), and those come instead
 *   the OUI SPY  its own Wi-Fi sniffer (hl_sniff.cpp), which runs while a probe hunt does (not
 *                while a mode's access point is up), on the one radio it shares with the BLE
 *                scan, the phone's link and the mesh
 *   both         a capture's frames while it takes Wi-Fi (rb_capture.cpp: the C5 sends no PROBE
 *                packets then)
 * The board holds the last two back as the C5 does (2 s a device), so whatever hears them, each
 * request counted is a FOXPROBE line (on USB always; over Bluetooth while less than PG_NEW_QUEUED
 * bytes wait for the phone, as the probe gate's first asks), a reading of Foxhunter's signal
 * (fox_probe_feed: the beeps, the sweep, the FOX line) and one on the fox track (FT_PROBE).
 *
 * While a probe hunt runs, the hunted name's channel is listened to. The Recon's C5 (c5_coscan.cpp,
 * a scanner that sends PROBE packets) hears Wi-Fi alone, and sits on the channel the name was last
 * heard on for FP_LOCK_MS after it (fox_probe_lock_ch). The OUI SPY's sniffer has the channel its
 * MAC targets have (hl_sniff_core.h hs_fox_t, a probe hunt's kind): it looks on every channel,
 * holds the one the name was loudest on over a sweep, counts only the requests heard there, and
 * looks again FP_LOCK_MS after the last of them.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fox_probe_core.h"

void fox_probe_service(void);                 /* the shell loop's service tick, every pass */
/* A probe request heard (shell loop): its sender (as on air), the name it asks for (n bytes, 0 a
 * wildcard probe), its signal and channel; held: already held back 2 s a device (the C5's). True
 * when it was the hunted name's, counted. */
bool fox_probe_heard(const uint8_t sa[6], const uint8_t *ssid, size_t n, int rssi, unsigned ch, bool held);
bool fox_probe_on(void);                      /* a probe hunt runs */
bool fox_probe_name(fp_name_t *out);          /* its name; false with none */
/* The last request counted: its sender ("" none yet) and ms since (-1 none yet). */
void fox_probe_last(char pmac[18], long *pago);
/* Any task (the OUI SPY's Wi-Fi task looks before it queues): the name is the one hunted. */
bool fox_probe_wants(const uint8_t *ssid, size_t n);
/* The channel the Recon's C5 listens on (c5_coscan.cpp): the one the name was last heard on,
 * within FP_LOCK_MS; 0 hop (none heard, too long ago, or no probe hunt). */
uint8_t fox_probe_lock_ch(void);
/* The hunt's key, whatever Foxhunter hunts (fox_probe_core.h fp_key): the MAC, "P" and 16 hex
 * digits for a probe hunt, "" none (or Foxhunter not running). The fox track, the sweep and the
 * screen tell hunts apart by it. */
void fox_hunt_id(char out[18]);
