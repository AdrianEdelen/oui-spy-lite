/* usb_sim: Serial, kept in sim::said */
#pragma once
#include "Arduino.h"
class SimOut : public Print {
public:
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *b, size_t n) override;
    using Print::write;
    operator bool() const { return true; }
};
extern SimOut simOut;
#define Serial simOut
