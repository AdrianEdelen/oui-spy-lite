#pragma once
// c5_slots.h - the C5's OTA slots as the display sees them (c5_ota.cpp): plain functions, nothing
// from Arduino, so the host tests check them (test/host/c5_slots_test.cpp).
//
// A C5 with three slots (C5VRX, the scanner, ESP-SDR: c5vrx/partitions-ota.csv) answers QUERY
// with two STATUS packets, {"run":..,"pend":..,"s0":{..},"s1":{..}} and {"s2":{..}}: three slots
// do not fit one link packet (link_ota.h). c5_status_merge puts the second into the first.
//
// An update goes into the slot that holds an image of its own kind; if none does, into an empty
// one. Never another kind's slot, never the one running: an update of the image running waits
// until the C5 runs another (c5boot), so the C5 never ends up with two of one kind. C5VRX before its kind marker
// says only its app name, c5vrx3; ESP-SDR has no marker at all, only its app name, esp_sdr.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define C5_SLOTS_MAX 3

// The second packet's object ({"s2":{...}}) put into the first ({...}): the result is
// {...,"s2":{...}}. Without a second packet (or one that will not fit) the first alone.
static inline void c5_status_merge(char *out, size_t n, const char *first, const char *s2)
{
    if (!n) return;
    snprintf(out, n, "%s", first ? first : "");
    size_t m = strlen(out), k = s2 ? strlen(s2) : 0;
    if (m < 2 || out[m - 1] != '}' || k < 8 || s2[0] != '{' || s2[k - 1] != '}') return;
    if (m + k - 1 > n) return;                          // no room: the first two slots alone
    out[m - 1] = ',';
    memcpy(out + m, s2 + 1, k - 2);                     // "s2":{...} without its outer braces
    out[m + k - 2] = '}';
    out[m + k - 1] = 0;
}

// What kind of C5 image this is, from its bytes: "reconvrx" (C5VRX), "reconrid" (the scanner),
// "esp_sdr" (ESP-SDR), or "" (unknown). The app name sits in the first 256 bytes, the kind
// marker anywhere.
static inline const char *c5_image_kind(const uint8_t *buf, uint32_t size)
{
    auto has = [&](const char *needle, uint32_t limit) {
        size_t nl = strlen(needle);
        if (limit > size) limit = size;
        for (uint32_t i = 0; i + nl <= limit; ++i)
            if (buf[i] == (uint8_t)needle[0] && !memcmp(buf + i, needle, nl)) return true;
        return false;
    };
    if (has("OUISPY-KIND=reconvrx", size) || has("c5vrx3", 256)) return "reconvrx";
    if (has("OUISPY-KIND=reconrid", size)) return "reconrid";
    if (has("esp_sdr", 256)) return "esp_sdr";
    return "";
}

// Whether the image running is still on trial, from its status: 1 ("pend":1, an image from before
// 2026-12-08 that has not confirmed itself yet), 0, or -1 (no "pend": an older receiver). Such an
// image confirmed itself after the packets that woke it were handled, so a BOOT among them made it
// confirm the switch's otadata entry instead of its own: ESP-SDR came back after every restart
// (link_ota.h). c5_ota.cpp asks again before it sends BOOT to one.
static inline int c5_status_pend(const char *status)
{
    const char *p = status ? strstr(status, "\"pend\":") : NULL;
    if (!p) return -1;
    return p[7] == '1' ? 1 : p[7] == '0' ? 0 : -1;
}

// One slot's object in the (merged) status, as text, "" when the status has none.
static inline void c5_slot_obj(const char *status, int slot, char *out, size_t n)
{
    char key[8];
    snprintf(key, sizeof(key), "\"s%d\":", slot);
    out[0] = 0;
    const char *q = strstr(status, key);
    if (!q) return;
    q += strlen(key);
    const char *e = strchr(q, '}');
    if (!e || *q != '{') return;
    size_t len = (size_t)(e - q + 1);
    if (len >= n) len = n - 1;
    memcpy(out, q, len);
    out[len] = 0;
}

// Does this slot object hold an image of that kind (by its kind marker or its app name)?
static inline bool c5_slot_is(const char *obj, const char *kind)
{
    if (!kind[0]) return false;
    char want[40];
    snprintf(want, sizeof(want), "\"kind\":\"%s\"", kind);
    if (strstr(obj, want)) return true;
    if (!strcmp(kind, "reconvrx") && strstr(obj, "\"app\":\"c5vrx3\"")) return true;
    if (!strcmp(kind, "esp_sdr") && strstr(obj, "\"app\":\"esp_sdr\"")) return true;
    return false;
}

// Where an image of this kind goes: BEGIN's b (slot + 1); 0 for "the spare, as before" when the
// C5 has not said what it holds (a C5 with the older receiver); -1 when there is nowhere safe
// (its kind is the image running, or no slot holds its kind and none is empty).
static inline int c5_slot_for(const char *status, const char *kind)
{
    if (!status || !status[0]) return 0;
    int run = -1, own = -1, empty = -1;
    const char *r = strstr(status, "\"run\":");
    if (r) run = atoi(r + 6);
    for (int sl = 0; sl < C5_SLOTS_MAX; ++sl) {
        char obj[160];
        c5_slot_obj(status, sl, obj, sizeof(obj));
        if (!obj[0]) continue;
        if (own < 0 && c5_slot_is(obj, kind)) own = sl;
        if (empty < 0 && sl != run && !strcmp(obj, "{}")) empty = sl;
    }
    if (own >= 0) return own == run ? -1 : own + 1;
    return empty < 0 ? -1 : empty + 1;
}
