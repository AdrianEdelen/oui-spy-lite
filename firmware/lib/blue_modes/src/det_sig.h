#pragma once
/**
 * det_sig.h - the Detector's signatures read straight from an advert's bytes.
 *
 * adv is the advert and its scan response as NimBLE-Arduino keeps them
 * (NimBLEAdvertisedDevice::getPayload(): one run of AD structures, length, type, data).
 * Walking the bytes here, rather than through NimBLE's parsed fields, sees every structure:
 * NimBLE's own parse keeps one Service Data and one Manufacturer Data slot, and a later one
 * overwrites an earlier one (an advert with Fast Pair's and Google's Service Data loses one).
 *
 * Pure C, host-tested (test/host/det_sig_test.cpp) with adverts laid out as the specs and the
 * published research give them.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A 16-bit SIG UUID v anywhere an advert names a service: the 16-bit lists (AD 0x02, 0x03),
 * the 32-bit lists (0x04, 0x05) holding it, the 128-bit lists (0x06, 0x07) holding it on the
 * Bluetooth base UUID, and Service Data (0x16; 0x20 and 0x21 on the base UUID). Samsung's
 * SmartTag, Tile and the DULT standard's trackers name theirs in Service Data alone. */
bool ds_has_svc16(const uint8_t *adv, size_t n, uint16_t v);

/* "6ba1b218-15a8-461f-9fa8-5dcae273eafd", or its 32 hex digits without the dashes (any case):
 * the 16 bytes in the order they are written. False when it is not one. */
bool ds_parse_uuid128(const char *s, uint8_t out[16]);

/* A 128-bit UUID (16 bytes in written order, as ds_parse_uuid128 gives them) in a 128-bit
 * service list (0x06, 0x07) or 128-bit Service Data (0x21). On air a 128-bit UUID is sent
 * least significant byte first: Meshtastic's 6ba1b218-... is fd ea 73 ... a1 6b. */
bool ds_has_uuid128(const uint8_t *adv, size_t n, const uint8_t uuid[16]);

/* Company data "CCCC:HEX[/MASK]": a Manufacturer Specific Data structure (0xFF) of company
 * CCCC (hex, the Bluetooth SIG company ID) whose bytes after the company ID match HEX under
 * MASK, byte by byte (0xFF a byte without a mask). Every 0xFF structure in the advert is
 * tried. "004C:121910/FFFF30" is an Apple Find My advert of an AirTag away from its owner.
 * False when the identifier is not one (as the mesh's ouispy-detector reads it). */
bool ds_mfr_match(const uint8_t *adv, size_t n, const char *id);

/* Google's Find Hub network (formerly Find My Device network, FMDN) frame of a tag: Service
 * Data 0xFEAA whose frame type is 0x40, or 0x41 while unwanted-tracking protection is on, at a
 * frame's length (21 or 22 bytes with a 160-bit EID, 33 or 34 with a 256-bit one), in an advert
 * whose Flags say LE only (bit 2, BR/EDR not supported), as a tag's frame is laid out (Find Hub
 * Network Accessory Specification, Table 15: 02 01 06). The frame type, or 0: Eddystone's own
 * frames (UID 0x00, URL 0x10, TLM 0x20, EID 0x30) never count, nor the same frame from a phone
 * or headphones, which support BR/EDR and cannot say LE only. */
uint8_t ds_fmdn(const uint8_t *adv, size_t n);

/* Whole-name pattern, case-insensitive: # a hex digit, ? any one character, * any run. */
bool ds_name_pattern(const char *pat, const char *name);

#ifdef __cplusplus
}
#endif
