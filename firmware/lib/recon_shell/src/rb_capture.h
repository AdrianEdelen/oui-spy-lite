/*
 * rb_capture.h - every radio at once: the C5's Wi-Fi (2.4 and 5 GHz),
 * 802.15.4 frames and Bluetooth advertising (the S3's own radio hears that
 * where no C5 does), beside the mesh and whatever mode runs.
 *
 * While it is on:
 *   - the C5 is asked for its PCAP role (c5_coscan.cpp), every frame;
 *   - the C5 scans Bluetooth too (rb_scan.cpp), and every packet it reports is
 *     taken as it was heard, repeats and scan responses too, whatever the
 *     running mode's own scan asked for;
 *   - each packet is summed up in a PKT line on the console (USB and the
 *     phone), at most `cap rate` a second shared out between the radios
 *     (pkt_share.h), the rest only counted; a probe
 *     request the phone's Probes page has not had goes past that budget
 *     (probe_gate.h: a device's first ask for a network at once, the same
 *     ask once a minute, never past the Bluetooth link's room);
 *   - PKTSTAT every second: per radio counts, shown / dropped, the file;
 *   - every packet whole goes to /sd/pcap/cap-NNNN.pcapng (one interface per
 *     radio: 802.11 with radiotap, 802.15.4 without FCS, Bluetooth LE link
 *     layer with its signal, btle_ll.h), when there is a card, safe there every
 *     5 s should the power go. capfiles / capget fetch it.
 *
 * Console: cap [on|off|status], cap rate <1-200>, cap radio w2|w5|zb|ble 0|1,
 *          cap ch hop|1-13, cap ft m|c|d (any), cap dwell <ms>, cap cfg.
 *   PKT {"r":"w2|w5|zb|ble","ch":6,"rssi":-60,"t":"beacon","sa":"..","da":"..",
 *        "bss":"..","ssid":"..","len":123}   (fields only when known)
 *       Bluetooth: "t":"adv" or "scan-rsp", "rnd":1 for a random address, "ssid" the name its
 *       sender gives (in this packet, or the last one that gave it), "adv" the packet's bytes in
 *       hex, for the phone's device page; "ch" is always 37, as the scan doesn't say (pkt_line.h)
 *   PKTSTAT {"on":1,"w2":n,"w5":n,"zb":n,"ble":n,"shown":n,"drop":n,"rate":20,
 *            "file":"cap-0001.pcapng","fbytes":n,"ram":n[,"ramfull":1]}
 *            (counts since the last one; ram: the copy in memory, ring:cap)
 */
#pragma once

#include <Arduino.h>

bool rb_cap_on(void);

/* PCAP's settings (NVS "cap"; `cap radio|ch|ft|dwell|cfg`, CAPCFG lines):
 * radios bit 0 Wi-Fi 2.4, 1 Wi-Fi 5, 2 802.15.4, 3 BLE; lock a 2.4 GHz
 * channel to stay on (0 hop); ft LINK_FT_* frame types; dwell ms a channel. */
struct RbCapCfg { uint8_t radios, lock, ft; uint16_t dwell; };
const RbCapCfg &rb_cap_cfg(void);
void rb_cap_set_cfg(const RbCapCfg &c);
void rb_cap_set(bool on);

/* From c5_coscan.cpp: a whole C5 frame (LINK_PHY_*). */
void rb_cap_frame(uint8_t phy, uint8_t ch, int8_t rssi, uint8_t rate, const uint8_t *d, uint16_t len);
/* From rb_scan.cpp: a Bluetooth packet as the scan reported it (addr least significant byte
 * first, addrType 0 public or 1 random, evt the report's kind: btle_ll.h). Any task. */
void rb_cap_ble(const uint8_t addr[6], uint8_t addrType, uint8_t evt, int8_t rssi, const uint8_t *adv, uint8_t len);
bool rb_cap_ble_on(void);      /* the capture is on with Bluetooth in it: the C5 is to scan for it */

/* The capture as a .pcapng in memory too (its start, header and whole packets: up to 4 MB
 * on the OUI SPY, which has no card slot, 1 MB on the Recon; rb_capture.cpp RAM_MAX):
 * downloadable as ring:cap with no card, and kept after cap off. */
uint32_t rb_cap_ram_size(void);
size_t rb_cap_ram_read(uint32_t off, uint8_t *buf, size_t n);
/* An update needs the room for its image (mesh_ota.cpp): the copy goes, and the running
 * capture keeps no more until the next cap on (the update restarts the board). */
void rb_cap_ram_release(void);
/* `capdel *` (mode_ctl.cpp): the copy of a capture that has stopped goes; false while one runs
 * (its copy is being written) or when there is none. */
bool rb_cap_ram_delete(void);

/* Wi-Fi probe requests for the phone's probe lists (PCAP > Probes, the wardrive's live
 * probes), through one gate (probe_gate.h) with the capture's own: the OUI SPY offers each one
 * its radio hears while no capture takes Wi-Fi (hl_sniff.cpp), the Recon each one its C5
 * scanner sends (c5_coscan.cpp), and those that go are lines of their own:
 *   PROBE {"mac":"AA:BB:CC:DD:EE:FF","rssi":-60,"ch":6,"band":"2g"[,"ssid":".."]}
 * rb_probe_offer: shell loop; true when it went (ssid n bytes, 0 for a wildcard probe).
 * rb_probe_recent: any task, read only: the pair went within the minute, so a burst's
 * repeats stop there.
 * Console: `probes`: OK probes offered N sent N repeat N held N [c5 every-role|survey-only
 * in N went N] (held: the Bluetooth link's backlog kept a first ask or a repeat back). */
bool rb_probe_offer(const uint8_t sa[6], const uint8_t *ssid, size_t n, int8_t rssi, uint8_t ch);
bool rb_probe_recent(const uint8_t sa[6], const uint8_t *ssid, size_t n);

/* For the CAPTURE screen (app_capture.cpp): the newest PKT lines summed up
 * (i = 0 newest; only the lines shown, at most `cap rate` a second), and per
 * radio (w2, w5, zb, ble) the packets since cap on and in the last second. */
struct RbCapRow {
    uint8_t r;          /* 0 w2, 1 w5, 2 zb, 3 ble */
    uint8_t ch;
    int8_t rssi;
    uint16_t len;
    uint32_t ms;
    char t[14];         /* "beacon", "probe-req", "adv", ... */
    char addr[18];      /* source (or destination, or PAN) */
    char name[33];      /* SSID or advertised name */
};
uint32_t rb_cap_seq(void);                 /* bumps with each new row */
bool rb_cap_row(int i, RbCapRow *o);
void rb_cap_counts(uint32_t tot[4], uint32_t last[4]);
const char *rb_cap_file(void);             /* the card file, "" with no card */

/* Every shell pass: PKTSTAT, file writes. */
void rb_cap_tick(void);
/* `cap ...`: true when the line was ours. */
bool rb_cap_console(const String &verb, const String &rest);
