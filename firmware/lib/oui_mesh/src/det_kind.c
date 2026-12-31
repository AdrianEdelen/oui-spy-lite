/**
 * det_kind.c - what a detection is (det_kind.h).
 */
#include "det_kind.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* An address's first three bytes, "00:25:DF:.." or "0025df..": 0 when it has fewer or is
 * not hex. */
static int oui3(const char *mac, uint8_t out[3])
{
    int n = 0, hi = -1;
    for (const char *p = mac; *p && n < 3; ++p) {
        if (*p == ':' || *p == '-' || *p == '.') continue;
        int v = hexval(*p);
        if (v < 0) return 0;
        if (hi < 0) {
            hi = v;
        } else {
            out[n++] = (uint8_t)(hi << 4 | v);
            hi = -1;
        }
    }
    return n == 3;
}

/* A 16-bit identifier in hex, "034D", "034d" or "0x034D": its value, or -1. */
static long hex16(const char *s)
{
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    long v = 0;
    int n = 0;
    for (; *s; ++s, ++n) {
        int d = hexval(*s);
        if (d < 0 || n >= 4) return -1;
        v = v << 4 | d;
    }
    return n ? v : -1;
}

/* A 128-bit UUID on the Bluetooth base UUID, 0000xxxx-0000-1000-8000-00805F9B34FB (with its
 * dashes or without): its 16-bit part, or -1 for any other UUID. */
static long base16(const char *s)
{
    static const char tail[] = "00001000800000805f9b34fb";
    char h[33];
    int n = 0;
    for (; *s; ++s) {
        if (*s == '-') continue;
        if (hexval(*s) < 0 || n >= 32) return -1;
        h[n++] = (char)tolower((unsigned char)*s);
    }
    if (n != 32 || memcmp(h, "0000", 4) || memcmp(h + 8, tail, 24)) return -1;
    h[8] = 0;
    return hex16(h + 4);
}

static int axonSvc(long v)
{
    static const long k_svc[] = { 0xFC81, 0xFE6B, 0xFE6C };
    for (size_t i = 0; i < sizeof(k_svc) / sizeof(k_svc[0]); ++i)
        if (v == k_svc[i]) return 1;
    return 0;
}

/* Another maker's body cam or police gear by its address (det_kind.h DK_BODYCAM): the IEEE
 * blocks of I-PRO, Motorola Solutions, WatchGuard Video, Digital Ally, Utility, Genetec and ShotSpotter. */
static int bodycamOui(const uint8_t o[3])
{
    static const uint8_t k_oui[][3] = {
        { 0xD4, 0x2D, 0xC5 },
        { 0x00, 0x04, 0x7D }, { 0x00, 0x18, 0x85 }, { 0x00, 0x1F, 0x92 }, { 0x4C, 0xCC, 0x34 },
        { 0x10, 0x74, 0x6F }, { 0x9C, 0x86, 0x2B }, { 0xB8, 0xE2, 0x8C },
        { 0x00, 0x1D, 0x96 }, { 0x00, 0x23, 0xBD }, { 0x00, 0x09, 0xBC }, { 0x00, 0x16, 0xED },
        { 0x00, 0xBF, 0x15 }, { 0x0C, 0xBF, 0x15 }, { 0xD4, 0x11, 0xD6 },
    };
    for (size_t i = 0; i < sizeof(k_oui) / sizeof(k_oui[0]); ++i)
        if (!memcmp(o, k_oui[i], 3)) return 1;
    return 0;
}

/* Motorola Solutions' 16-bit service UUIDs (det_kind.h DK_BODYCAM). */
static int bodycamSvc(long v) { return v == 0xFD8E || v == 0xFE04; }

/* The trackers' 16-bit service UUIDs (det_kind.h DK_TRACKER). */
static int trackerSvc(long v)
{
    static const long k_svc[] = { 0xFD5A, 0xFD59, 0xFEED, 0xFEEC, 0xFE33, 0xFA25, 0xFCB2 };
    for (size_t i = 0; i < sizeof(k_svc) / sizeof(k_svc[0]); ++i)
        if (v == k_svc[i]) return 1;
    return 0;
}

/* s starts with p, case aside. */
static int startsCi(const char *s, const char *p)
{
    for (; *p; ++s, ++p)
        if (tolower((unsigned char)*s) != tolower((unsigned char)*p)) return 0;
    return 1;
}

/* Google Find Hub, as the Detector reports its own frame check: "FEAA:40" or "FEAA:41". */
static int findHub(const char *m)
{
    if (m[0] == '0' && (m[1] == 'x' || m[1] == 'X')) m += 2;
    return startsCi(m, "feaa:4") && (m[6] == '0' || m[6] == '1') && !m[7];
}

/* Apple Find My away from its owner, "004C:1219<status>...": an AirTag, a Find My accessory or
 * AirPods, never an iPhone, iPad or Mac (status 00), nor a rule that names no status. */
static int findMy(const char *m)
{
    if (!startsCi(m, "004c:1219")) return 0;
    int h = hexval(m[9]), l = h < 0 ? -1 : hexval(m[10]);
    return l >= 0 && (h | l);
}

/* Meshtastic's service UUID 6ba1b218-15a8-461f-9fa8-5dcae273eafd, dashes or none, as much of it
 * as the mesh carries (17 characters): its first 15 hex digits at least, every one that is there. */
static int meshtastic(const char *m)
{
    static const char want[] = "6ba1b21815a8461f9fa85dcae273eafd";
    int n = 0;
    for (; *m; ++m) {
        if (*m == '-') continue;
        if (n >= 32 || tolower((unsigned char)*m) != want[n]) return 0;
        ++n;
    }
    return n >= 15;
}

uint8_t det_kind(const char *mac, const char *match, uint8_t type, const char *desc)
{
    uint8_t k = 0, o[3];
    if (!mac) mac = "";
    if (!match) match = "";
    if (!desc) desc = "";
    int addr = oui3(mac, o);
    if (addr && o[0] == 0x00 && o[1] == 0x25 && o[2] == 0xDF) k |= DK_AXON;
    if (type == DK_FT_CID && hex16(match) == 0x034D) k |= DK_AXON;
    if (type == DK_FT_SVC && axonSvc(hex16(match))) k |= DK_AXON;
    if (type == DK_FT_UUID128 && axonSvc(base16(match))) k |= DK_AXON;
    if (addr && bodycamOui(o)) k |= DK_BODYCAM;
    if (type == DK_FT_CID && hex16(match) == 0x04EC) k |= DK_BODYCAM;
    if (type == DK_FT_SVC && bodycamSvc(hex16(match))) k |= DK_BODYCAM;
    if (type == DK_FT_UUID128 && bodycamSvc(base16(match))) k |= DK_BODYCAM;
    if (type == DK_FT_SVC && (trackerSvc(hex16(match)) || findHub(match))) k |= DK_TRACKER;
    if (type == DK_FT_UUID128 && trackerSvc(base16(match))) k |= DK_TRACKER;
    if (type == DK_FT_MFR && findMy(match)) k |= DK_TRACKER;
    if (type == DK_FT_UUID128 && meshtastic(match)) k |= DK_MESHT;
    if (!strncmp(desc, "FLOCK ", 6)) k |= DK_FLOCK;
    if (!strncmp(desc, "FOXHUNT TARGET", 14)) k |= DK_FOX;
    return k;
}
