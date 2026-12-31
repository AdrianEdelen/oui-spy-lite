/*
 * pkt_line.h - the capture's PKT lines put together (rb_capture.cpp printPkt): a field added at a
 * time, never past the line's end however much was asked, and a Bluetooth advertisement's line
 * whole, its bytes included, so the phone's device page can read the advert out (app
 * lib/data/ble_adv.dart):
 *
 *   PKT {"r":"ble","ch":37,"rssi":-60,"t":"adv","sa":"AA:BB:CC:DD:EE:FF","rnd":1,
 *        "ssid":"name","adv":"0201061AFF4C00...","len":31}
 *
 * "t" is "adv" or "scan-rsp", a scan response: the packet a device answers the scan with, which
 * most give their names in. "ch" is always 37: the scan doesn't say which advertising channel it
 * heard. "ssid" is the complete or short name in the packet, or the one its sender gave last when
 * the packet has none. "adv" is the packet's bytes, as many whole ones as the line has room for:
 * every byte of a legacy one (31 at most), about 110 of an extended one; "len" is always the whole
 * count.
 *
 * Plain C++ with no Arduino, for the host tests (test/host/pkt_line_test.cpp).
 */
#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The room a line keeps for its end, ,"len":65535} and the NUL. */
#define PKT_TAIL_ROOM 14

/* printf at [n] of [line] ([cap] bytes): the new length, never past cap - 1 (a field that does
 * not fit is cut, and every later one is too), so cap - n never wraps. */
static inline int pkt_add(char *line, size_t cap, int n, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static inline int pkt_add(char *line, size_t cap, int n, const char *fmt, ...)
{
    if (!cap) return 0;
    if (n < 0) n = 0;
    if ((size_t)n >= cap - 1) {
        line[cap - 1] = 0;                         /* full: it ends there */
        return (int)cap - 1;
    }
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(line + n, cap - (size_t)n, fmt, ap);
    va_end(ap);
    if (k < 0) {
        line[n] = 0;
        return n;
    }
    return (size_t)n + (size_t)k < cap ? n + k : (int)cap - 1;
}

/* [n] bytes of a name as a JSON string's inside: a quote or backslash escaped, anything else
 * that isn't printable ASCII a dot. [o] holds [cap] bytes, the NUL included. */
static inline void pkt_json_str(char *o, size_t cap, const uint8_t *s, int n)
{
    size_t k = 0;
    if (!cap) return;
    for (int i = 0; i < n && k + 2 < cap; i++) {
        char c = (char)s[i];
        if (c == '"' || c == '\\') o[k++] = '\\', o[k++] = c;
        else if ((uint8_t)c < 0x20 || (uint8_t)c > 0x7e) o[k++] = '.';
        else o[k++] = c;
    }
    o[k] = 0;
}

/* ,"key":"0A1B..." at [n]: as many whole bytes of [d] as fit with [keep] bytes still free after
 * it (the line's end, its NUL included); nothing at all when not one byte fits. The new length. */
static inline int pkt_add_hex(char *line, size_t cap, int n, const char *key, const uint8_t *d, size_t len, size_t keep)
{
    static const char hx[] = "0123456789ABCDEF";
    if (n < 0) n = 0;
    if (!d || !len || !cap || (size_t)n >= cap) return n;
    if (keep < 1) keep = 1;                        /* the NUL at least */
    size_t kl = strlen(key);
    size_t room = cap - (size_t)n;                 /* from [n] to the end, the NUL included */
    size_t fixed = kl + 6;                         /* ,"key":" and the closing quote */
    if (room < fixed + 2 + keep) return n;
    size_t bytes = (room - fixed - keep) / 2;
    if (bytes > len) bytes = len;
    char *o = line + n;
    size_t k = 0;
    o[k++] = ',';
    o[k++] = '"';
    memcpy(o + k, key, kl);
    k += kl;
    o[k++] = '"';
    o[k++] = ':';
    o[k++] = '"';
    for (size_t i = 0; i < bytes; i++) {
        o[k++] = hx[d[i] >> 4];
        o[k++] = hx[d[i] & 15];
    }
    o[k++] = '"';
    o[k] = 0;
    return n + (int)k;
}

/* The complete (0x09) or short (0x08) name in an advert's structures, as pkt_json_str puts it
 * (32 bytes of it at most); false when it advertises none. A structure that runs past the end
 * stops the read. */
static inline bool pkt_ble_name(const uint8_t *d, int len, char *o, size_t cap)
{
    if (cap) o[0] = 0;
    for (int q = 0; d && q + 1 < len;) {
        uint8_t l = d[q];
        if (!l || q + 1 + l > len) break;
        if ((d[q + 1] == 0x09 || d[q + 1] == 0x08) && l > 1) {
            pkt_json_str(o, cap, d + q + 2, l - 1 > 32 ? 32 : l - 1);
            return true;
        }
        q += 1 + l;
    }
    return false;
}

/* A Bluetooth packet's whole PKT line in [line] ([cap] bytes, 400 holds every legacy one whole):
 * its kind [t], its address [mac] (most significant byte first), [rnd] a random one, the name in
 * it, or [known], the one its sender gave before ("" for none, as pkt_ble_name left it; the one
 * used is also left in [name], [nameCap] bytes, for the CAPTURE screen), its bytes and its length.
 * The line's length. */
static inline int pkt_ble_line(char *line, size_t cap, uint8_t ch, int8_t rssi, const char *t, const uint8_t mac[6], bool rnd,
                               const uint8_t *adv, uint16_t len, const char *known, char *name, size_t nameCap)
{
    char nm[70];
    int n = pkt_add(line, cap, 0, "PKT {\"r\":\"ble\",\"ch\":%u,\"rssi\":%d,\"t\":\"%s\",\"sa\":\"%02X:%02X:%02X:%02X:%02X:%02X\"%s",
                    ch, rssi, t, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], rnd ? ",\"rnd\":1" : "");
    bool named = pkt_ble_name(adv, len, nm, sizeof nm);
    if (!named && known && known[0] && strlen(known) < sizeof nm) {
        memcpy(nm, known, strlen(known) + 1);
        named = true;
    }
    if (name && nameCap) {
        size_t k = strlen(nm) < nameCap - 1 ? strlen(nm) : nameCap - 1;
        memcpy(name, nm, k);
        name[k] = 0;
    }
    /* the name only whole: a cut one would end the string without its quote */
    if (named && (size_t)n + 10 + strlen(nm) + PKT_TAIL_ROOM <= cap) n = pkt_add(line, cap, n, ",\"ssid\":\"%s\"", nm);
    n = pkt_add_hex(line, cap, n, "adv", adv, len, PKT_TAIL_ROOM);
    return pkt_add(line, cap, n, ",\"len\":%u}", len);
}
