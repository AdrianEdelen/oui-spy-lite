// chat_svc_test's NVS: a map, its writes counted, and full on demand (the bench Recon's NVS is).
#pragma once
#include <Arduino.h>
#include <map>
#include <string>
#include <vector>
extern std::map<std::string, std::vector<uint8_t>> g_nvs;
extern int g_nvsWrites;
extern bool g_nvsFull;
class Preferences {
    std::string ns;

public:
    bool begin(const char *n, bool = false) { ns = n; return true; }
    void end() {}
    size_t putBytes(const char *k, const void *v, size_t n)
    {
        if (g_nvsFull) return 0;
        g_nvsWrites++;
        g_nvs[ns + "/" + k] = std::vector<uint8_t>((const uint8_t *)v, (const uint8_t *)v + n);
        return n;
    }
    size_t getBytes(const char *k, void *v, size_t max)
    {
        auto it = g_nvs.find(ns + "/" + k);
        if (it == g_nvs.end() || it->second.size() > max) return 0;
        memcpy(v, it->second.data(), it->second.size());
        return it->second.size();
    }
};
