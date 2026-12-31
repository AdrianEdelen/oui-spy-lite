// chat_svc_test's Arduino core: what chat.cpp uses of it (String, Serial, millis, micros).
#pragma once
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <strings.h>

uint32_t millis();
uint32_t micros();

class String {
public:
    String() {}
    String(const char *c) : s(c ? c : "") {}
    String(const std::string &x) : s(x) {}
    unsigned length() const { return (unsigned)s.size(); }
    const char *c_str() const { return s.c_str(); }
    char operator[](unsigned i) const { return i < s.size() ? s[i] : 0; }
    bool operator==(const String &o) const { return s == o.s; }
    bool operator==(const char *o) const { return s == o; }
    bool operator!=(const String &o) const { return s != o.s; }
    bool operator!=(const char *o) const { return s != o; }
    String &operator+=(const String &o) { s += o.s; return *this; }
    String &operator+=(const char *o) { s += o; return *this; }
    bool startsWith(const char *p) const { return s.compare(0, strlen(p), p) == 0; }
    bool endsWith(const char *p) const
    {
        size_t n = strlen(p);
        return s.size() >= n && s.compare(s.size() - n, n, p) == 0;
    }
    bool equalsIgnoreCase(const char *p) const { return strcasecmp(s.c_str(), p) == 0; }
    String substring(unsigned a) const { return a >= s.size() ? String("") : String(s.substr(a)); }
    String substring(unsigned a, unsigned b) const { return a >= s.size() || b <= a ? String("") : String(s.substr(a, b - a)); }
    int indexOf(char c, unsigned from = 0) const { size_t i = s.find(c, from); return i == std::string::npos ? -1 : (int)i; }
    long toInt() const { return atol(s.c_str()); }
    void trim()
    {
        size_t a = 0, b = s.size();
        while (a < b && isspace((unsigned char)s[a])) a++;
        while (b > a && isspace((unsigned char)s[b - 1])) b--;
        s = s.substr(a, b - a);
    }

private:
    std::string s;
};

struct HostSerial {
    size_t printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
    size_t println(const char *s);
    size_t println(const String &s) { return println(s.c_str()); }
    size_t write(const uint8_t *b, size_t n);
};
extern HostSerial Serial;
