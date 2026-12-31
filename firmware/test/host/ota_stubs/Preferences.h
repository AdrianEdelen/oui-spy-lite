// Host stand-in for NVS in test/host/mesh_ota_test.cpp (ahead of stubs/Preferences.h, which keeps
// nothing): each simulated board's own, kept across its restart. The calls mesh_ota.cpp makes, as
// Arduino's Preferences does them: a namespace exists once opened read-write, a read-only begin
// of one never made fails, getBytes into too small a buffer gets nothing.
#pragma once
#include <Arduino.h>
#include <cstddef>
#include <string>

bool host_nvs_open(const char *ns, bool readOnly);
bool host_nvs_has(const char *ns, const char *key);
size_t host_nvs_get(const char *ns, const char *key, void *out, size_t n);
size_t host_nvs_put(const char *ns, const char *key, const void *in, size_t n);
bool host_nvs_remove(const char *ns, const char *key);

class Preferences {
    std::string ns_;
    bool open_ = false, ro_ = true;

public:
    bool begin(const char *ns, bool readOnly = false)
    {
        ns_ = ns;
        ro_ = readOnly;
        open_ = host_nvs_open(ns, readOnly);
        return open_;
    }
    void end() { open_ = false; }
    bool isKey(const char *key) { return open_ && host_nvs_has(ns_.c_str(), key); }
    size_t getBytes(const char *key, void *buf, size_t n) { return open_ ? host_nvs_get(ns_.c_str(), key, buf, n) : 0; }
    size_t putBytes(const char *key, const void *buf, size_t n) { return open_ && !ro_ ? host_nvs_put(ns_.c_str(), key, buf, n) : 0; }
    bool remove(const char *key) { return open_ && !ro_ && host_nvs_remove(ns_.c_str(), key); }
};
