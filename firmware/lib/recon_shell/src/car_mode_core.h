/**
 * car_mode_core.h - CAR MODE's plugging in again (car_mode.cpp), the pure part: test/host/car_mode_test.cpp runs it.
 *
 * With the car's ignition the radio's port has power, and the Recon on it, before its Android is up: it looks at what
 * is plugged in once, too early to open an app for it, and not again. So a Recon with a host on its port that nobody
 * reads for a while takes its pull-up off the line for a moment and is plugged in anew: Android opens the app for it,
 * as its owner told it to the first time. Three times, then no more until the host has gone and come back (the car's
 * next start, a radio that slept).
 *
 * The same when the app was reading and is gone (Android ends an app behind another one when it wants its memory, and
 * tells nobody): three times from then. One that reads again is left alone, however often.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RP_TIMES 3
#define RP_GONE_MS 400u                    /* the pull-up off: longer than a hub looks for */
#define RP_BACK_MS 6000u                   /* our own doing: the host away so long is not the host gone */
#define RP_GAP_MS 30000u                   /* between two of them at least */
#define RP_VAIN 9                          /* that nobody read after any: no more (a host that takes long to come back) */
#define RP_READ_MS 10000u                  /* read for so long: somebody does */
#define RP_OWN_MS 60000u                   /* the host gone this long after the last of them: of its own accord */
static const uint32_t k_rpAt[RP_TIMES] = { 40000, 75000, 130000 };         /* after the host came */
static const uint32_t k_rpShut[RP_TIMES] = { 20000, 60000, 150000 };       /* after the last that was read */
typedef struct {
    bool host;                             /* a host is there ... */
    bool read;                             /* ... and has read ... */
    bool open;                             /* ... and does now, ... */
    uint32_t from;                         /* ... from then on */
    uint32_t since;                        /* since it came, or read last */
    uint8_t n;                             /* how many times it was done since */
    uint8_t vain;                          /* the same whatever host it was, since one read */
    uint32_t last;                         /* the last of them */
} replug_t;

/* Every pass. on: CAR MODE; host: a USB host is on the port; open: someone reads there. True: now. */
static inline bool rp_tick(replug_t *r, bool on, bool host, bool open, uint32_t now)
{
    if (!host) {
        if (r->host && !(r->n && now - r->last < RP_BACK_MS)) {
            r->host = false;
            if (!r->vain || now - r->last > RP_OWN_MS) r->vain = 0;
        }
        return false;
    }
    if (!r->host) {
        r->host = true;
        r->read = r->open = false;
        r->since = now;
        r->n = 0;
    }
    if (open && !r->open) r->from = now;
    r->open = open;
    if (open) {
        r->read = true;
        r->since = now;
        r->n = 0;
        if (now - r->from >= RP_READ_MS) r->vain = 0;
        return false;
    }
    if (!on || r->n >= RP_TIMES || r->vain >= RP_VAIN) return false;
    if (now - r->since < (r->read ? k_rpShut : k_rpAt)[r->n] || (r->vain && now - r->last < RP_GAP_MS)) return false;
    r->n++;
    r->vain++;
    r->last = now;
    return true;
}

/* Whether somebody reads the port. Two ways to tell, either is enough.
 * asks: the host asks the port for data (an IN token), which it does all the time while someone there has it open and
 * at no other time.
 * room: what the Recon sends stays in the port's one packet until the host fetches it. So an empty one is sent now and
 * then, and two in a row that went were read (one can go with the bus's own reset, as the host sets the port up). The
 * packet is seldom free while much is being sent: looked at every pass. */
#define RD_SET_MS 3000u                    /* the host sets the port up */
#define RD_ASK_MS 1000u                    /* an empty one so often */
#define RD_SHUT_MS 3000u                   /* neither for so long: nobody reads */
typedef struct {
    bool host;                             /* a host is there ... */
    uint32_t since;                        /* ... since */
    bool sent;                             /* an empty one was sent, at ... */
    uint32_t ask;
    uint8_t got;                           /* so many fetched in a row (2: someone reads) ... */
    uint32_t at;                           /* ... the last then */
} reads_t;

/* Every pass. host: as above. send: send an empty one now. */
static inline bool rd_tick(reads_t *r, bool host, bool room, bool asks, uint32_t now, bool *send)
{
    *send = false;
    if (!host || !r->host) {
        r->host = host;
        r->since = now;
        r->sent = false;
        r->got = 0;
        return false;
    }
    if (now - r->since < RD_SET_MS) return false;
    if (asks) {
        r->got = 2;
        r->at = now;
    }
    if (room && (!r->sent || now - r->ask >= RD_ASK_MS)) {
        if (r->sent) {
            if (r->got && now - r->at >= RD_SHUT_MS) r->got = 0;
            if (r->got < 2) r->got++;
            r->at = now;
        }
        *send = r->sent = true;
        r->ask = now;
    }
    return r->got >= 2 && now - r->at < RD_SHUT_MS;
}
