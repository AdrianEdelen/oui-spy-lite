// Host stand-in for the NimBLE calls the wardriver's own scan makes (test/host only): the
// stack is never up, so the scan is never started.
#pragma once
#include <Arduino.h>

#define BLE_ADDR_RANDOM 1

class NimBLEAddress {
public:
    const uint8_t *getNative() const { return v; }

private:
    uint8_t v[6] = {};
};

class NimBLEAdvertisedDevice {
public:
    NimBLEAddress getAddress() { return {}; }
    bool haveManufacturerData() { return false; }
    std::string getManufacturerData() { return {}; }
    bool haveName() { return false; }
    std::string getName() { return {}; }
    uint8_t getAddressType() { return 0; }
    int getRSSI() { return 0; }
    bool haveAppearance() { return false; }
    uint16_t getAppearance() { return 0; }
    uint8_t *getPayload() { return nullptr; }
    size_t getPayloadLength() { return 0; }
};

class NimBLEAdvertisedDeviceCallbacks {
public:
    virtual ~NimBLEAdvertisedDeviceCallbacks() {}
    virtual void onResult(NimBLEAdvertisedDevice *d) = 0;
};

class NimBLEScan {
public:
    void setAdvertisedDeviceCallbacks(NimBLEAdvertisedDeviceCallbacks *, bool) {}
    void setActiveScan(bool) {}
    void setInterval(int) {}
    void setWindow(int) {}
    void setMaxResults(int) {}
    bool start(uint32_t, void *, bool) { return true; }
    void stop() {}
};

class NimBLEDevice {
public:
    static bool getInitialized() { return false; }
    static NimBLEScan *getScan()
    {
        static NimBLEScan s;
        return &s;
    }
};
