/* usb_desc.h - USB descriptors of what a Recon's USB-C meets, for the host tests: a PlutoSDR running its firmware,
 * one in its update mode, a mesh detect, something else. */
#pragma once

#include <stdint.h>

#include <initializer_list>
#include <vector>

typedef std::vector<uint8_t> V;

static inline void add(V &v, std::initializer_list<int> b)
{
    for (int x : b) v.push_back((uint8_t)x);
}
static inline void endp(V &v, int addr, int attr, int mps, int iv = 0) { add(v, { 7, 5, addr, attr, mps & 255, mps >> 8, iv }); }
static inline void intf(V &v, int n, int alt, int eps, int cls, int sub, int pro, int str = 0) { add(v, { 9, 4, n, alt, eps, cls, sub, pro, str }); }
static inline void done(V &v, int nintf)
{
    V h;
    const int len = (int)v.size() + 9;
    add(h, { 9, 2, len & 255, len >> 8, nintf, 1, 0, 0x80, 250 });
    v.insert(v.begin(), h.begin(), h.end());
}

static inline V plutoDesc(int mps = 64)
{
    V v;
    add(v, { 8, 11, 0, 2, 2, 2, 0xFF, 4 });               /* RNDIS */
    intf(v, 0, 0, 1, 2, 2, 0xFF);
    add(v, { 5, 0x24, 0, 0x10, 1 });
    add(v, { 5, 0x24, 1, 0, 1 });
    add(v, { 4, 0x24, 2, 0 });
    add(v, { 5, 0x24, 6, 0, 1 });
    endp(v, 0x81, 3, 8, 32);
    intf(v, 1, 0, 2, 10, 0, 0);
    endp(v, 0x82, 2, mps);
    endp(v, 0x01, 2, mps);
    intf(v, 2, 0, 2, 8, 6, 0x50);                         /* its disk */
    endp(v, 0x83, 2, mps);
    endp(v, 0x02, 2, mps);
    add(v, { 8, 11, 3, 2, 2, 2, 1, 7 });                  /* its serial port */
    intf(v, 3, 0, 1, 2, 2, 1);
    add(v, { 5, 0x24, 0, 0x10, 1 });
    endp(v, 0x84, 3, 10, 32);
    intf(v, 4, 0, 2, 10, 0, 0);
    endp(v, 0x85, 2, mps);
    endp(v, 0x03, 2, mps);
    intf(v, 5, 0, 6, 2, 0, 0, 12);                        /* IIO: three pipes, IN then OUT */
    for (int k = 0; k < 3; ++k) {
        endp(v, 0x86 + k, 2, mps);
        endp(v, 0x04 + k, 2, mps);
    }
    done(v, 6);
    return v;
}

/* an ESP32-S3's USB Serial/JTAG, a mesh detect's port */
static inline V nodeDesc()
{
    V v;
    add(v, { 8, 11, 0, 2, 2, 2, 0, 0 });
    intf(v, 0, 0, 1, 2, 2, 0);
    add(v, { 5, 0x24, 0, 0x10, 1 });
    add(v, { 4, 0x24, 2, 2 });
    endp(v, 0x82, 3, 64, 1);
    intf(v, 1, 0, 2, 10, 2, 0);
    endp(v, 0x01, 2, 64, 1);
    endp(v, 0x81, 2, 64, 1);
    intf(v, 2, 0, 2, 255, 255, 1);
    endp(v, 0x02, 2, 64, 1);
    endp(v, 0x83, 2, 64, 1);
    done(v, 3);
    return v;
}

/* a Pluto in its update mode (DFU): the same maker, no radio to talk to */
static inline V dfuDesc()
{
    V v;
    intf(v, 0, 0, 0, 0xFE, 1, 2, 4);
    add(v, { 9, 0x21, 1, 0, 0, 0, 2, 0x10, 1 });
    done(v, 1);
    return v;
}

/* a keyboard */
static inline V otherDesc()
{
    V v;
    intf(v, 0, 0, 1, 3, 1, 1);
    add(v, { 9, 0x21, 0x11, 1, 0, 1, 0x22, 63, 0 });
    endp(v, 0x81, 3, 8, 10);
    done(v, 1);
    return v;
}

static inline V deviceDesc(int vid, int pid)
{
    V v;
    add(v, { 18, 1, 0, 2, 0xEF, 2, 1, 64, vid & 255, vid >> 8, pid & 255, pid >> 8, 0x00, 0x05, 1, 2, 3, 1 });
    return v;
}
