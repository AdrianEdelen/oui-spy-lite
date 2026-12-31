// Host stand-in for NVS (test/host only): nothing is kept, every read gets its default.
#pragma once
#include <Arduino.h>

class Preferences {
public:
    bool begin(const char *, bool = false) { return true; }
    void end() {}
    bool getBool(const char *, bool d = false) { return d; }
    size_t putBool(const char *, bool) { return 1; }
    uint16_t getUShort(const char *, uint16_t d = 0) { return d; }
    size_t putUShort(const char *, uint16_t) { return 2; }
    size_t putBytes(const char *, const void *, size_t n) { return n; }
    size_t getBytesLength(const char *) { return 0; }
    size_t getBytes(const char *, void *, size_t) { return 0; }
};
