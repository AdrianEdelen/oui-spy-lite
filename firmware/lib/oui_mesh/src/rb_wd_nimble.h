#pragma once
/*
 * rb_wd_nimble.h - one call from a mode's NimBLE advert callback hands the
 * advert to the Recon's wardriver (rb_wardrive.h). It does nothing while the
 * wardriver is off. NimBLE-Arduino 1.4.
 */
#include <NimBLEDevice.h>
#include "rb_wardrive.h"

static inline void rb_wd_nimble(NimBLEAdvertisedDevice *d)
{
    if (!d || !wdOn()) return;
    /* a copy: getAddress() returns a temporary and getNative() points into it, so a pointer
     * kept past this line reads a dead stack slot (the mac below took it: a mirrored half) */
    const NimBLEAddress a = d->getAddress();
    const uint8_t *n = a.getNative();                 /* least significant byte first */
    uint8_t mac[6] = { n[5], n[4], n[3], n[2], n[1], n[0] };
    uint16_t mfr = 0;
    bool hasMfr = false;
    if (d->haveManufacturerData()) {
        std::string m = d->getManufacturerData();
        if (m.size() >= 2) hasMfr = true, mfr = (uint8_t)m[0] | ((uint8_t)m[1] << 8);
    }
    std::string name = d->haveName() ? d->getName() : std::string();
    wdBleAdvert(mac, d->getAddressType() == BLE_ADDR_RANDOM, (int8_t)d->getRSSI(), name.c_str(), hasMfr, mfr,
                d->haveAppearance() ? d->getAppearance() : 0, d->getPayload(), (int)d->getPayloadLength());
}
