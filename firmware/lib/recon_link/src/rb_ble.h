/*
 * rb_ble.h - the Recon's console over Bluetooth LE, for the OUI-SPY phone
 * app (iPhones can't open USB serial; Android can skip the cable).
 *
 * Nordic UART service, the same lines as USB both ways:
 *   service 6E400001-B5A3-F393-E0A9-E50E24DCCA9E
 *   RX      6E400002-...  write / write without response: lines in, '\n' ends one
 *   TX      6E400003-...  notify: every console line, chunked to the MTU, with
 *                          FPV link packets (A5 5A ...) between them while the
 *                          app streams FPV
 * Up to RB_BLE_LINKS links at once (two phones, or a phone reconnecting while
 * its old link times out): the console goes to the newest paired, subscribed
 * one, and a phone that writes takes it. A paired phone that connects again
 * replaces its own older link at once, so a reconnect never waits on the
 * supervision timeout. Advertising goes on while there is a free slot.
 *
 * Pairing is bonded, MITM-protected (passkey): the Recon shows a 6-digit PIN
 * on its screen and the phone asks for it. Nothing reaches an unpaired
 * connection: TX is only sent once the link is encrypted and authenticated,
 * and RX needs the same. The fleet key is never printed, so it never
 * crosses this link.
 *
 * The NimBLE stack is shared with the running mode's BLE scan (the radio is
 * time-shared, as the mesh shares WiFi). On by default; `ble 0|1|forget` on
 * the console (rb_mesh.cpp) and the SETTINGS app change it (NVS "recon-ble").
 */
#pragma once

#include <Arduino.h>

/* After the mode started (it may have brought NimBLE up its own way). */
void rb_ble_begin(void);
/* Every shell loop pass: sends queued output, shows the pairing PIN. */
void rb_ble_tick(void);

/* A paired phone is connected and subscribed to TX. */
bool rb_ble_ready(void);
class NimBLEScan;
void rb_ble_scan_cap(NimBLEScan *sc);   /* while a phone is linked: a scan gets half the radio */
/* A phone is connected (paired or not yet). */
bool rb_ble_connected(void);

#define RB_BLE_LINKS 3   /* the NimBLE build's CONFIG_BT_NIMBLE_MAX_CONNECTIONS */
/* Links now: paired ones (phones) and all of them (with ones still pairing). */
int rb_ble_phones(void);
int rb_ble_links(void);
/* Peer address of paired link i (0 = the one with the console), "" when none:
 * "AA:BB:CC:DD:EE:FF". */
const char *rb_ble_peer(int i);
/* Drops every link (bonds are kept: the phones reconnect on their own). */
void rb_ble_drop(void);
/* The shared radio was just lent to Wi-Fi (a station join, a Wi-Fi scan). Joining a network
 * can leave the ESP32-S3's Bluetooth controller unable to finish any packet it is given
 * (every later link goes quiet while staying up), so with no phone linked the controller is
 * reset now, before one links. With a phone linked rb_ble_tick's wedge check resets it. */
void rb_ble_radio_used(void);
/* Resets the Bluetooth controller now (links drop, paired phones reconnect): `ble reset`. */
void rb_ble_reset(const char *why);

/* Console output (rb_out): queued while rb_ble_ready(). When the queue is
 * full the rest of that line is dropped, so the phone only sees whole lines. */
void rb_ble_text(const uint8_t *b, size_t n);
/* An FPV link packet: queued whole, or not at all. */
bool rb_ble_packet(const uint8_t *pkt, size_t n);
size_t rb_ble_room(void);
/* Bytes waiting for the phone (0 with no phone): bulk output (a wardrive catch-up) goes
 * only while little waits, so live lines never queue behind it. */
size_t rb_ble_queued(void);

/* Throughput, for `fpv blestat`: running byte counters (put_total - sent_total
 * is what waits), and the link the phone agreed to. */
typedef struct {
    uint64_t put_total, sent_total;
    size_t queued;
    uint32_t notifies, stalls, ticks;   /* stalls: a notify the stack refused (pool full) */
    uint16_t mtu, latency;
    uint32_t itvl_us;
    uint8_t tx_phy, rx_phy;             /* 1 = 1M, 2 = 2M, 3 = coded */
} rb_ble_stats_t;
void rb_ble_stats(rb_ble_stats_t *st);
/* Ask the phone for the 2M PHY, 251-byte data length and a 7.5-15 ms interval
 * once each connection is paired (`fpv blelink 0|1`, off until measured). */
void rb_ble_set_fast(bool on);
bool rb_ble_fast(void);

/* One line for `ble`: advertising, links made and dropped (and why the last went), what
 * the health check had to fix, internal heap ("heap" free, "big" its largest block, "hmin"
 * the lowest it has been since boot), the scans (rb_scan_diag). "BLEDIAG {...}" */
const char *rb_ble_diag(void);

/* Console input: bytes the phone wrote (-1 = none). */
int rb_ble_read(void);

/* Settings. */
bool rb_ble_enabled(void);
void rb_ble_set_enabled(bool on);   /* saved; takes effect after a reboot */
void rb_ble_forget(void);           /* drops every link, deletes every bond, a new address key */
const char *rb_ble_name(void);      /* "OUI-SPY Recon A1B2C3" */
/* The name in the adverts. Shown by default, as before: name and public address (NVS "nameon",
 * true until set). Hidden when asked (no name in them, the GAP device name empty too, and a
 * private address made new every 15 minutes), and then shown while a pairing window is open (from
 * the public address then): 3 minutes from start-up on a board with no screen or with no phone
 * paired, after a forget, or when asked. It closes when a new phone pairs. A forget also makes the board a new
 * identity key for its private addresses (rb_ble.cpp). */
bool rb_ble_name_always(void);
void rb_ble_set_name_always(bool on);
void rb_ble_name_window(void);           /* shown from now for 3 minutes: pair a phone */
uint32_t rb_ble_name_window_left(void);  /* ms of the window left, 0 none */
bool rb_ble_name_shown(void);            /* the adverts carry it now */
const char *rb_ble_state(void);     /* "off" "advertising" "pairing" "connected" */
/* Set when a phone's pairing failed (cleared by reading): most often a phone
 * that kept an old pairing this Recon forgot, which has to forget it too. */
bool rb_ble_pair_failed(void);
uint32_t rb_ble_pin(void);          /* the PIN being shown, 0 = none (the owner's own is never shown) */
/* The owner's own pairing PIN (ble_pin_core.h), kept in NVS: 0 when none is set, and then a Recon
 * makes a new one for every pairing and shows it, and an OUI SPY, which has no screen, has 123456.
 * Set: 6 digits, not starting with 0, or 0 for none; false otherwise. The phones paired stay
 * paired. Held: too many wrong tries, so it is not asked for now. */
uint32_t rb_ble_own_pin(void);
bool rb_ble_set_own_pin(uint32_t pin);
bool rb_ble_own_pin_held(void);

/* True while a phone connects and takes its first sync: the S3's BLE scans
 * are held off (rb_ble.cpp phoneFirst). */
bool rb_ble_holding(void);
