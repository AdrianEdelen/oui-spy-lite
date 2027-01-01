// buzz_test's NVS: namespaces of keys in memory, kept across a made-up restart, full on demand. As IDF's:
// a read-only open of a namespace never written fails (the caller's default stands); writing the value a
// key already holds writes nothing, so it succeeds even when full.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
struct BuzzNvs {
    std::map<std::string, std::map<std::string, uint32_t>> ns;
    std::map<std::string, std::map<std::string, std::string>> str_ns;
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
        bool have = g_nvs.ns.count(n) != 0 || g_nvs.str_ns.count(n) != 0;
        if (!have && (readOnly || g_nvs.full)) return started = false;
        if (!have) g_nvs.ns[n];
        return started = true;
    }
    void end() { started = false; }
    bool isKey(const char *k)
    {
        if (!started || !k) return false;
        auto nit = g_nvs.ns.find(n);
        if (nit != g_nvs.ns.end() && nit->second.count(k) != 0) return true;
        auto sit = g_nvs.str_ns.find(n);
        return sit != g_nvs.str_ns.end() && sit->second.count(k) != 0;
    }
    bool remove(const char *k)
    {
        if (!started || ro || !k) return false;
        bool removed = false;
        auto nit = g_nvs.ns.find(n);
        if (nit != g_nvs.ns.end()) removed = nit->second.erase(k) > 0 || removed;
        auto sit = g_nvs.str_ns.find(n);
        if (sit != g_nvs.str_ns.end()) removed = sit->second.erase(k) > 0 || removed;
        return removed;
    }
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
        if (it != m.end() && it->second == (v ? 1u : 0u)) return 1;
        if (g_nvs.full) return 0;
        g_nvs.writes++;
        m[k] = v ? 1u : 0u;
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
        return it == m.end() ? def : (uint16_t)it->second;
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
    uint32_t getUInt(const char *k, uint32_t def = 0)
    {
        if (!started) return def;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        return it == m.end() ? def : it->second;
    }
    size_t putUInt(const char *k, uint32_t v)
    {
        if (!started || ro) return 0;
        auto &m = g_nvs.ns[n];
        auto it = m.find(k);
        if (it != m.end() && it->second == v) return 4;
        if (g_nvs.full) return 0;
        g_nvs.writes++;
        m[k] = v;
        return 4;
    }
    size_t getString(const char *k, char *value, size_t maxLen)
    {
        if (!started || !k || !value || !maxLen) return 0;
        auto sit = g_nvs.str_ns.find(n);
        if (sit == g_nvs.str_ns.end()) return 0;
        auto it = sit->second.find(k);
        if (it == sit->second.end()) return 0;
        size_t len = it->second.size();
        if (len >= maxLen) len = maxLen - 1;
        std::memcpy(value, it->second.c_str(), len);
        value[len] = '\0';
        return len;
    }
    size_t putString(const char *k, const char *v)
    {
        if (!started || ro || !k || !v) return 0;
        auto &m = g_nvs.str_ns[n];
        auto it = m.find(k);
        if (it != m.end() && it->second == v) return it->second.size();
        if (g_nvs.full) return 0;
        g_nvs.writes++;
        m[k] = v;
        return m[k].size();
    }
};
