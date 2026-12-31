#pragma once
/**
 * ble_pin_core.h - the PIN a phone types to pair with this board over Bluetooth: the owner's own, or
 * the board's (rb_ble.cpp; set with `blepin`, SETTINGS > PHONE > PAIRING PIN, or the app's Settings).
 *
 * With none of its owner's set, a Recon makes a new PIN for every pairing and shows it on its screen;
 * an OUI SPY has no screen and takes 123456. The owner's own is six digits, not starting with 0, and
 * is kept on the board: the same at every pairing. The Recon's screen then says to type it, and never
 * what it is.
 *
 * A PIN that stays the same can be learned by trying. LE Secure Connections checks it a bit a round
 * and stops at the first wrong one, so every wrong try gives part of it away: some 11-21 tries and
 * whoever tries has it. So after BLE_PIN_TRIES wrong ones the owner's own is held, and not asked for:
 * a Recon shows a new PIN on its screen for each pairing again, an OUI SPY takes no new phone. It is
 * asked for again once a phone has paired with the PIN on the screen, when it is set again, or after
 * a restart (the count is not kept: a write to flash for every stranger's try would wear it). A phone
 * paired already is never asked for a PIN, so none of this touches it.
 *
 * Plain C, no hardware: host-tested (test/host/ble_pin_test.cpp).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_PIN_TRIES 3                            /* wrong ones before the owner's own is held */

typedef struct {
    uint32_t own;                                  /* the owner's own PIN, 0 none */
    uint8_t wrong;                                 /* wrong tries at it since a phone last paired */
} ble_pin_t;

static inline bool ble_pin_ok(uint32_t v) { return v >= 100000 && v <= 999999; }

/* What was typed as a PIN: six digits, not starting with 0, and nothing else. 0 when it is not one. */
static inline uint32_t ble_pin_parse(const char *s)
{
    uint32_t v = 0;
    size_t n = 0;
    if (!s) return 0;
    for (; s[n]; n++) {
        if (n == 6 || s[n] < '0' || s[n] > '9') return 0;
        v = v * 10 + (uint32_t)(s[n] - '0');
    }
    return n == 6 && ble_pin_ok(v) ? v : 0;
}

/* Too many wrong tries at the owner's own: not asked for now. */
static inline bool ble_pin_held(const ble_pin_t *p) { return p->own && p->wrong >= BLE_PIN_TRIES; }

/* The next phone to pair types the owner's own. */
static inline bool ble_pin_asks_own(const ble_pin_t *p) { return p->own && !ble_pin_held(p); }

/* A phone typed a wrong one; [own]: it was the owner's own that was asked for. */
static inline void ble_pin_wrong(ble_pin_t *p, bool own)
{
    if (own && p->own && p->wrong < BLE_PIN_TRIES) p->wrong++;
}

/* A phone paired with the PIN it was asked for. */
static inline void ble_pin_paired(ble_pin_t *p) { p->wrong = 0; }

/* The owner's own from now on; 0: none. False, and nothing changed, when it is no PIN. */
static inline bool ble_pin_set(ble_pin_t *p, uint32_t v)
{
    if (v && !ble_pin_ok(v)) return false;
    p->own = v;
    p->wrong = 0;
    return true;
}

#ifdef __cplusplus
}
#endif
