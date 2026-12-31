// chat_svc_test's SPIFFS: files in a map, writes counted; remove and rename as the Arduino FS has them.
#pragma once
#include <Arduino.h>
#include <map>
#include <string>
#include <vector>
extern std::map<std::string, std::vector<uint8_t>> g_fs;
extern int g_fsWrites;
class File {
    std::string path;
    bool ok = false, wr = false;
    size_t pos = 0;

public:
    File() {}
    File(const std::string &p, bool w) : path(p), ok(true), wr(w)
    {
        if (w) g_fs[p].clear();
    }
    explicit operator bool() const { return ok && (wr || g_fs.count(path)); }
    size_t write(const uint8_t *b, size_t n)
    {
        g_fsWrites++;
        auto &v = g_fs[path];
        v.insert(v.end(), b, b + n);
        return n;
    }
    size_t read(uint8_t *b, size_t n)
    {
        auto &v = g_fs[path];
        size_t c = v.size() - pos < n ? v.size() - pos : n;
        memcpy(b, v.data() + pos, c);
        pos += c;
        return c;
    }
    void close() {}
};
struct SPIFFSFS {
    bool begin(bool) { return true; }
    File open(const char *p, const char *mode) { return File(p, mode[0] == 'w'); }
    bool remove(const char *p) { return g_fs.erase(p) > 0; }
    bool rename(const char *a, const char *b)
    {
        auto it = g_fs.find(a);
        if (it == g_fs.end()) return false;
        g_fs[b] = it->second;
        g_fs.erase(a);
        return true;
    }
};
extern SPIFFSFS SPIFFS;
