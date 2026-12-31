#pragma once
#include <stdio.h>
#include <stdlib.h>
// Signed tenths of degrees, Wi-Fi carrier, Bluetooth power, optional
// SHT40 temperature and relative humidity in tenths. No free text.
static bool cpzFormat(const char *p, char *out, size_t cap) {
    long v[5];
    int n = 0;
    while (*p && n < 5) {
        if (*p != '-' && (*p < '0' || *p > '9')) return false;
        char *end;
        long x = strtol(p, &end, 10);
        if (end == p || end-p > 5 || x < -450 || x > 1300) return false;
        v[n++] = x;
        if (!*end) { p = end; break; }
        if (*end != ' ' || !end[1]) return false;
        p = end+1;
    }
    if (*p || (n != 3 && n != 5) || v[1]<0 || v[1]>1 || v[2]<0 || v[2]>1) return false;
    int k = snprintf(out, cap, "\"kind\":\"cardputer\",\"cpu_c\":%.1f,\"wifi\":%ld,\"bt\":%ld", v[0]/10., v[1], v[2]);
    if (k < 0 || (size_t)k >= cap) return false;
    if (n == 3) return true;
    if (v[4]<0 || v[4]>1000) return false;
    int m = snprintf(out+k, cap-k, ",\"temp_c\":%.1f,\"rh\":%.1f", v[3]/10., v[4]/10.);
    return m > 0 && (size_t)m < cap-k;
}
