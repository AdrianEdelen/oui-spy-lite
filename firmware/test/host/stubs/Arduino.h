// Host stand-in for the parts of the Arduino core the wardriver uses (test/host only).
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <math.h>
#include <string>

using std::max;
using std::min;

uint32_t millis();
uint32_t micros();

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define portENTER_CRITICAL_SAFE(m) ((void)(m))
#define portEXIT_CRITICAL_SAFE(m) ((void)(m))

// The core's bit macros, as it defines them: a function of one of these names breaks the board's
// build, so it breaks this one too.
#define bitRead(value, bit) (((value) >> (bit)) & 0x01)
#define bitSet(value, bit) ((value) |= (1UL << (bit)))
#define bitClear(value, bit) ((value) &= ~(1UL << (bit)))
#define bitToggle(value, bit) ((value) ^= (1UL << (bit)))
#define bitWrite(value, bit, bitvalue) ((bitvalue) ? bitSet(value, bit) : bitClear(value, bit))
#define lowByte(w) ((uint8_t)((w) & 0xff))
#define highByte(w) ((uint8_t)((w) >> 8))

class String {
public:
    String() {}
    String(const char *c) : s(c ? c : "") {}
    String(const std::string &x) : s(x) {}
    String(char c) : s(1, c) {}
    String(int v) : s(std::to_string(v)) {}
    String(unsigned v) : s(std::to_string(v)) {}
    String(long v) : s(std::to_string(v)) {}
    String(unsigned long v) : s(std::to_string(v)) {}
    String(double v, int dec = 2)
    {
        char b[48];
        snprintf(b, sizeof b, "%.*f", dec, v);
        s = b;
    }
    unsigned length() const { return (unsigned)s.size(); }
    const char *c_str() const { return s.c_str(); }
    bool operator==(const String &o) const { return s == o.s; }
    bool operator==(const char *o) const { return s == o; }
    bool operator!=(const String &o) const { return s != o.s; }
    bool operator!=(const char *o) const { return s != o; }
    String &operator+=(const String &o) { s += o.s; return *this; }
    String &operator+=(const char *o) { s += o; return *this; }
    String &operator+=(char c) { s += c; return *this; }
    String operator+(const String &o) const { return String(s + o.s); }
    String operator+(const char *o) const { return String(s + o); }
    bool startsWith(const char *p) const { return s.compare(0, strlen(p), p) == 0; }
    String substring(unsigned a) const { return a >= s.size() ? String("") : String(s.substr(a)); }
    String substring(unsigned a, unsigned b) const { return a >= s.size() || b <= a ? String("") : String(s.substr(a, b - a)); }
    int indexOf(char c, unsigned from = 0) const { size_t i = s.find(c, from); return i == std::string::npos ? -1 : (int)i; }
    int indexOf(const char *c, unsigned from = 0) const { size_t i = s.find(c, from); return i == std::string::npos ? -1 : (int)i; }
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

class Print {
public:
    virtual ~Print() {}
    virtual size_t write(uint8_t c) = 0;
    virtual size_t write(const uint8_t *b, size_t n)
    {
        for (size_t i = 0; i < n; i++) write(b[i]);
        return n;
    }
    size_t write(const char *s) { return write((const uint8_t *)s, strlen(s)); }
    size_t printf(const char *fmt, ...)
    {
        char b[2048];
        va_list a;
        va_start(a, fmt);
        int n = vsnprintf(b, sizeof b, fmt, a);
        va_end(a);
        if (n < 0) return 0;
        if (n >= (int)sizeof b) n = sizeof b - 1;
        return write((const uint8_t *)b, n);
    }
    size_t println(const char *s)
    {
        size_t n = write(s);
        return n + write((const uint8_t *)"\r\n", 2);
    }
    size_t println() { return write((const uint8_t *)"\r\n", 2); }
};

class Stream : public Print {
public:
    virtual int available() = 0;
    virtual int read() = 0;
    virtual int peek() = 0;
    virtual void flush() {}
    virtual int availableForWrite() { return 0; }
};

// ::Serial, the USB port (rb_out.h reaches it by that name).
class HostSerial : public Stream {
public:
    void begin(unsigned long) {}
    void setTxTimeoutMs(uint32_t) {}
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    int availableForWrite() override;
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *b, size_t n) override;
    using Print::write;
    operator bool() const;
};
extern HostSerial Serial;
