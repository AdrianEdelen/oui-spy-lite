// led_switch_test's NVS: namespaces of byte-sized keys in memory, kept across a made-up restart, full on
// demand, or one namespace's writes failing alone (failNs: room for one write and not the other). As
// IDF's: a read-only open of a namespace never written fails (the caller's default stands); writing the
// value a key already holds writes nothing, so it succeeds even when full.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
struct LedNvs {
    std::map<std::string, std::map<std::string, uint8_t>> ns;
    bool full = false;
    std::string failNs;
    int writes = 0;
};
extern LedNvs g_nvs;
class Preferences {
    std::string n;
    bool started = false, ro = false;

    size_t put(const char *k, uint8_t v)
    {
        if (!started || ro) return 0;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        if (it != m.end() && it->second == v) return 1;
        if (g_nvs.full || n == g_nvs.failNs) return 0;
        g_nvs.writes++;
        m[k] = v;
        return 1;
    }
    bool get(const char *k, uint8_t *v)
    {
        if (!started) return false;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        if (it == m.end()) return false;
        *v = it->second;
        return true;
    }

public:
    bool begin(const char *name, bool readOnly = false)
    {
        n = name;
        ro = readOnly;
        bool have = g_nvs.ns.count(n) != 0;
        if (!have && (readOnly || g_nvs.full || n == g_nvs.failNs)) return started = false;
        if (!have) g_nvs.ns[n];
        return started = true;
    }
    void end() { started = false; }
    bool getBool(const char *k, bool def = false)
    {
        uint8_t v;
        return get(k, &v) ? v != 0 : def;
    }
    size_t putBool(const char *k, bool v) { return put(k, v ? 1 : 0); }
    uint8_t getUChar(const char *k, uint8_t def = 0)
    {
        uint8_t v;
        return get(k, &v) ? v : def;
    }
    size_t putUChar(const char *k, uint8_t v) { return put(k, v); }
};
