/* usb_sim: settings that last as long as the test */
#pragma once
#include <stdint.h>
#include <string.h>

#include <map>
#include <string>

#include "Arduino.h"

class Preferences {
public:
    static std::map<std::string, std::string> &all()
    {
        static std::map<std::string, std::string> m;
        return m;
    }
    bool begin(const char *ns, bool = false)
    {
        n = ns;
        return true;
    }
    void end() {}
    bool isKey(const char *k) { return all().count(key(k)) != 0; }
    bool remove(const char *k) { return all().erase(key(k)) != 0; }
    bool getBool(const char *k, bool d = false) { return get<uint8_t>(k, d) != 0; }
    uint8_t getUChar(const char *k, uint8_t d = 0) { return get(k, d); }
    int8_t getChar(const char *k, int8_t d = 0) { return get(k, d); }
    uint16_t getUShort(const char *k, uint16_t d = 0) { return get(k, d); }
    int16_t getShort(const char *k, int16_t d = 0) { return get(k, d); }
    uint32_t getUInt(const char *k, uint32_t d = 0) { return get(k, d); }
    int32_t getInt(const char *k, int32_t d = 0) { return get(k, d); }
    size_t putBool(const char *k, bool v) { return put<uint8_t>(k, v); }
    size_t putUChar(const char *k, uint8_t v) { return put(k, v); }
    size_t putChar(const char *k, int8_t v) { return put(k, v); }
    size_t putUShort(const char *k, uint16_t v) { return put(k, v); }
    size_t putShort(const char *k, int16_t v) { return put(k, v); }
    size_t putUInt(const char *k, uint32_t v) { return put(k, v); }
    size_t putInt(const char *k, int32_t v) { return put(k, v); }

private:
    std::string n;
    std::string key(const char *k) const { return n + "/" + k; }
    template <typename T> T get(const char *k, T d)
    {
        auto i = all().find(key(k));
        if (i == all().end() || i->second.size() != sizeof(T)) return d;
        memcpy(&d, i->second.data(), sizeof d);
        return d;
    }
    template <typename T> size_t put(const char *k, T v)
    {
        all()[key(k)] = std::string((const char *)&v, sizeof v);
        return sizeof v;
    }
};
