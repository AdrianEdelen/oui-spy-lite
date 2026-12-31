// talk_voice_test's NVS: TALK's few keys, kept in a map.
#pragma once
#include <Arduino.h>
#include <map>
#include <string>
extern std::map<std::string, int> g_nvs;
class Preferences {
public:
    bool begin(const char *, bool = false) { return true; }
    void end() {}
    bool getBool(const char *k, bool d) { return g_nvs.count(k) ? g_nvs[k] != 0 : d; }
    uint8_t getUChar(const char *k, uint8_t d) { return g_nvs.count(k) ? (uint8_t)g_nvs[k] : d; }
    size_t putBool(const char *k, bool v) { g_nvs[k] = v; return 1; }
    size_t putUChar(const char *k, uint8_t v) { g_nvs[k] = v; return 1; }
};
