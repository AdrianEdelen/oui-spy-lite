#pragma once
/**
 * rid_serial.h - a drone's serial number as Remote ID sends it (ANSI/CTA-2063-A): a 4-character
 * manufacturer code, a length character ('1'-'9' = 1-9, 'A'-'F' = 10-15) and exactly that many
 * characters of the maker's own serial, digits and capital letters only. The app reads it the
 * same way (rid_lookup.dart RidSerial).
 *
 * rid_ssid_serial() reads a Wi-Fi network named RID-<serial> (sky-spy-c5, rid.cpp): DJI's drones
 * name their Wi-Fi Beacon Remote ID so, "RID-" and the 20-character serial (DJI's own Remote ID
 * FAQ, its Agras and Enterprise guides). A name that holds a well-formed serial, its length
 * character agreeing, is that drone's; any other name is not a drone. Never "RID_": that is
 * ArduRemoteID's setup network, "RID_" and the board's MAC in 12 hex digits, no serial (whose
 * 5th digit can be the length character that makes it look like one).
 *
 * rid_same_aircraft() says when two reports with these IDs are one drone (one heard on several
 * radios, each on its own address: the DASH app's drones, dash_link.h; the card's flights,
 * sd_log_core.cpp; the phone's, drone_links.dart). Only an ID that names one aircraft:
 *  - a serial number (ODID ID type 1), and only a well-formed CTA-2063-A one: a module that sends
 *    the same made-up number on every unit would make two drones one;
 *  - a UTM-assigned UUID (3) or a specific session ID (4), made unique on purpose;
 *  - an ID with no type (0: a node that did not say) only when it reads as a CTA-2063-A serial.
 * Never a CAA registration ID (2): on many registries it is the operator's (the FAA's number for
 * a recreational flyer covers every one of their drones), so two drones flown by one person can
 * send the same one.
 *
 * Plain C, no Arduino: the C5 scanner and the S3 both use it, and the host tests check it
 * (test/host/dash_link_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#define RID_SERIAL_MAX 20   /* ODID_ID_SIZE */

/* ODID ID types */
#define RID_IDT_NONE    0
#define RID_IDT_SERIAL  1
#define RID_IDT_CAA     2
#define RID_IDT_UTM     3
#define RID_IDT_SESSION 4

/* The length character's value, or -1. */
static inline int rid_serial_len_char(char c)
{
    if (c >= '1' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline bool rid_serial_char(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'); }

/* s (n characters, or up to its NUL when n < 0) is a CTA-2063-A serial, capitals as sent. */
static inline bool rid_cta_serial_n(const char *s, int n)
{
    if (!s) return false;
    if (n < 0) {
        n = 0;
        while (s[n] && n <= RID_SERIAL_MAX) n++;
    }
    if (n < 6 || n > RID_SERIAL_MAX) return false;
    for (int i = 0; i < n; ++i)
        if (!rid_serial_char(s[i])) return false;
    return rid_serial_len_char(s[4]) == n - 5;
}

static inline bool rid_cta_serial(const char *s) { return rid_cta_serial_n(s, -1); }

/* An SSID of n bytes (not NUL-terminated, as a beacon carries it): out (RID_SERIAL_MAX + 1)
 * gets the serial, in capitals, when the name is RID-<serial> ("rid" in any case) and the serial
 * is well formed. */
static inline bool rid_ssid_serial(const uint8_t *ssid, int n, char *out)
{
    if (!ssid || n < 4 + 6 || n > 4 + RID_SERIAL_MAX) return false;
    if ((ssid[0] | 0x20) != 'r' || (ssid[1] | 0x20) != 'i' || (ssid[2] | 0x20) != 'd' || ssid[3] != '-')
        return false;
    int k = n - 4;
    char id[RID_SERIAL_MAX + 1];
    for (int i = 0; i < k; ++i) {
        char c = (char)ssid[4 + i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        id[i] = c;
    }
    id[k] = 0;
    if (!rid_cta_serial_n(id, k)) return false;
    for (int i = 0; i <= k; ++i) out[i] = id[i];
    return true;
}

/* An ID's length with any trailing spaces left off (a field padded with them). */
static inline int rid_id_len(const char *id)
{
    int n = id ? (int)strlen(id) : 0;
    while (n > 0 && id[n - 1] == ' ') n--;
    return n;
}

/* The ID, of ODID type `type`, names one aircraft (see above). */
static inline bool rid_id_names_one(const char *id, uint8_t type)
{
    int n = rid_id_len(id);
    if (!n) return false;
    switch (type) {
    case RID_IDT_NONE:
    case RID_IDT_SERIAL: return rid_cta_serial_n(id, n);
    case RID_IDT_UTM:
    case RID_IDT_SESSION: return true;
    default: return false;   /* a CAA registration (2), or a type Remote ID does not define */
    }
}

/* Two reports sending these IDs are one drone. */
static inline bool rid_same_aircraft(const char *a, uint8_t ta, const char *b, uint8_t tb)
{
    if (!rid_id_names_one(a, ta) || !rid_id_names_one(b, tb)) return false;
    int na = rid_id_len(a), nb = rid_id_len(b);
    return na == nb && !strncasecmp(a, b, (size_t)na);
}
