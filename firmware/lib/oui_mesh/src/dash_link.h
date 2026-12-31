#pragma once
// dash_link.h - one drone heard on several radios (rb_dash.cpp): its Bluetooth Remote ID, its
// Wi-Fi beacon or NAN Remote ID, a Wi-Fi network named RID-<serial> (sky-spy-c5). Each comes on
// an address of its own and the mesh carries each as a drone of its own; the DASH app keeps
// them as one drone, matched by the ID they all send, and its card lists the other addresses.
// Plain functions, nothing from Arduino, so the host tests check them
// (test/host/dash_link_test.cpp).
//
// Matched only by an ID that names one aircraft (rid_serial.h rid_same_aircraft: a well-formed
// serial, a UTM UUID or a session ID; never a CAA registration, never a made-up number).
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include "rid_serial.h"

#define DASH_LINKS 4   // other addresses kept per drone

struct DashLinks {
    uint8_t n;
    char mac[DASH_LINKS][18];   // "AA:BB:CC:DD:EE:FF"
    uint8_t src[DASH_LINKS];    // the radio it came on: rid.cpp RID_SRC_* (0 Wi-Fi beacon, 1 Wi-Fi NAN, 2 BLE)
};

// Where mac is among the links, or -1.
static inline int dash_link_idx(const DashLinks *l, const char *mac)
{
    for (int i = 0; i < l->n && i < DASH_LINKS; ++i)
        if (!strcasecmp(l->mac[i], mac)) return i;
    return -1;
}

// mac is the drone whose own address is own, heard on radio src: listed (its radio brought up
// to date when it is already). Full: the newest takes the last place. Returns true when the
// list changed.
static inline bool dash_link_add(DashLinks *l, const char *own, const char *mac, uint8_t src)
{
    if (!mac || !mac[0] || (own && !strcasecmp(own, mac))) return false;
    int k = dash_link_idx(l, mac);
    if (k >= 0) {
        if (l->src[k] == src) return false;
        l->src[k] = src;
        return true;
    }
    k = l->n < DASH_LINKS ? l->n++ : DASH_LINKS - 1;
    strncpy(l->mac[k], mac, sizeof(l->mac[k]) - 1);
    l->mac[k][sizeof(l->mac[k]) - 1] = 0;
    for (char *p = l->mac[k]; *p; ++p)
        if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    l->src[k] = src;
    return true;
}
