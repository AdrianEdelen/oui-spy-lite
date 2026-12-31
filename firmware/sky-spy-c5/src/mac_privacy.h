/**
 * mac_privacy.h - the C5's Wi-Fi station and soft-AP addresses, new at random each start (TALK's
 * ESP-NOW frames come from it). mac_privacy.cpp.
 */
#pragma once
#include <stdint.h>

void mac_privacy_boot(void);           /* first in setup(), before Wi-Fi starts */
void mac_privacy_seed(void);           /* once Wi-Fi is up: the secret for the next starts, made once */
int mac_privacy_now(uint8_t out[6]);   /* the station's address now: 1 not the factory one, 0 the factory one, -1 not known */
/* FREEDRIVER (netcheck.cpp): a station address for one join only, at random from the RNG (the radio
 * is on, so it is true random), locally administered and unicast, never this start's own or the
 * factory one; and this start's own, to give the station back after. */
void mac_privacy_fresh(uint8_t out[6]);
void mac_privacy_sta(uint8_t out[6]);
