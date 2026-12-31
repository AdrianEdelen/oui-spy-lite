// piezo_voice_test's Arduino core: the test's own clock, and as much of String as a console line needs.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
uint32_t millis(void);
uint32_t micros(void);
class String {
    std::string s;

public:
    String(const char *c = "") : s(c) {}
    String(const std::string &x) : s(x) {}
    unsigned length() const { return (unsigned)s.size(); }
    const char *c_str() const { return s.c_str(); }
    bool operator==(const char *o) const { return s == o; }
    bool operator!=(const char *o) const { return s != o; }
    String substring(unsigned a) const { return a >= s.size() ? String("") : String(s.substr(a)); }
};
