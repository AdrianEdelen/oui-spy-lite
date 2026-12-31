// buzz_test's NVS: namespaces of keys in memory, kept across a made-up restart, full on demand. As IDF's:
// a read-only open of a namespace never written fails (the caller's default stands); writing the value a
// key already holds writes nothing, so it succeeds even when full.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
struct BuzzNvs {
    std::map<std::string, std::map<std::string, uint16_t>> ns;
    bool full = false;
    int writes = 0;
};
extern BuzzNvs g_nvs;
class Preferences {
    std::string n;
    bool started = false, ro = false;

public:
    bool begin(const char *name, bool readOnly = false)
    {
        n = name;
        ro = readOnly;
        bool have = g_nvs.ns.count(n) != 0;
        if (!have && (readOnly || g_nvs.full)) return started = false;
        if (!have) g_nvs.ns[n];
        return started = true;
    }
    void end() { started = false; }
    bool getBool(const char *k, bool def = false)
    {
        if (!started) return def;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        return it == m.end() ? def : it->second != 0;
    }
    size_t putBool(const char *k, bool v)
    {
        if (!started || ro) return 0;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        if (it != m.end() && it->second == (v ? 1 : 0)) return 1;
        if (g_nvs.full) return 0;
        g_nvs.writes++;
        m[k] = v ? 1 : 0;
        return 1;
    }
    uint8_t getUChar(const char *k, uint8_t def = 0)
    {
        if (!started) return def;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        return it == m.end() ? def : (uint8_t)it->second;
    }
    size_t putUChar(const char *k, uint8_t v)
    {
        if (!started || ro) return 0;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        if (it != m.end() && it->second == v) return 1;
        if (g_nvs.full) return 0;
        g_nvs.writes++;
        m[k] = v;
        return 1;
    }
    uint16_t getUShort(const char *k, uint16_t def = 0)
    {
        if (!started) return def;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        return it == m.end() ? def : it->second;
    }
    size_t putUShort(const char *k, uint16_t v)
    {
        if (!started || ro) return 0;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        if (it != m.end() && it->second == v) return 2;
        if (g_nvs.full) return 0;
        g_nvs.writes++;
        m[k] = v;
        return 2;
    }
};
