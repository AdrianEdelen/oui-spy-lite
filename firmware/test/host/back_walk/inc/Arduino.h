// Host stand-in for the Arduino core, enough for the Recon's screen code (test/host/back_walk).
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
#include <strings.h>

using std::max;
using std::min;

#ifndef PI
#define PI 3.1415926535897932384626433832795
#endif
#define IRAM_ATTR
#define DRAM_ATTR
#define RTC_DATA_ATTR
#define RTC_NOINIT_ATTR
#define EXT_RAM_ATTR
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define FALLING 2
#define RISING 1
#define CHANGE 3
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))
#define radians(deg) ((deg) * DEG_TO_RAD)
#define degrees(rad) ((rad) * RAD_TO_DEG)
#define DEG_TO_RAD 0.017453292519943295769236907684886
#define RAD_TO_DEG 57.295779513082320876798154814105
#define bitRead(value, bit) (((value) >> (bit)) & 0x01)
#define lowByte(w) ((uint8_t)((w) & 0xff))
#define highByte(w) ((uint8_t)((w) >> 8))

#include "esp_system.h"
uint32_t millis();
uint32_t micros();
void delay(uint32_t);
void delayMicroseconds(uint32_t);
void pinMode(int, int);
void digitalWrite(int, int);
int digitalRead(int);
int analogRead(int);
long random(long);
long random(long, long);
void yield();
int digitalPinToInterrupt(int);
void attachInterrupt(int, void (*)(void), int);

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define portENTER_CRITICAL_SAFE(m) ((void)(m))
#define portEXIT_CRITICAL_SAFE(m) ((void)(m))
#define portENTER_CRITICAL_ISR(m) ((void)(m))
#define portEXIT_CRITICAL_ISR(m) ((void)(m))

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
    String(double v, int dec = 2) { char b[48]; snprintf(b, sizeof b, "%.*f", dec, v); s = b; }
    unsigned length() const { return (unsigned)s.size(); }
    bool isEmpty() const { return s.empty(); }
    const char *c_str() const { return s.c_str(); }
    char operator[](unsigned i) const { return i < s.size() ? s[i] : 0; }
    char &operator[](unsigned i) { return s[i]; }
    char charAt(unsigned i) const { return i < s.size() ? s[i] : 0; }
    bool operator==(const String &o) const { return s == o.s; }
    bool operator==(const char *o) const { return s == o; }
    bool operator!=(const String &o) const { return s != o.s; }
    bool operator!=(const char *o) const { return s != o; }
    bool operator<(const String &o) const { return s < o.s; }
    String &operator+=(const String &o) { s += o.s; return *this; }
    String &operator+=(const char *o) { s += o; return *this; }
    String &operator+=(char c) { s += c; return *this; }
    String &operator+=(int v) { s += std::to_string(v); return *this; }
    String operator+(const String &o) const { return String(s + o.s); }
    String operator+(const char *o) const { return String(s + o); }
    String operator+(char c) const { return String(s + c); }
    friend String operator+(const char *a, const String &b) { return String(std::string(a) + b.s); }
    bool startsWith(const char *p) const { return s.compare(0, strlen(p), p) == 0; }
    bool startsWith(const String &p) const { return startsWith(p.c_str()); }
    bool endsWith(const char *p) const { size_t n = strlen(p); return s.size() >= n && s.compare(s.size() - n, n, p) == 0; }
    bool endsWith(const String &p) const { return endsWith(p.c_str()); }
    bool equalsIgnoreCase(const String &o) const { return strcasecmp(s.c_str(), o.s.c_str()) == 0; }
    bool equals(const String &o) const { return s == o.s; }
    String substring(unsigned a) const { return a >= s.size() ? String("") : String(s.substr(a)); }
    String substring(unsigned a, unsigned b) const { return a >= s.size() || b <= a ? String("") : String(s.substr(a, b - a)); }
    int indexOf(char c, unsigned from = 0) const { size_t i = s.find(c, from); return i == std::string::npos ? -1 : (int)i; }
    int indexOf(const char *c, unsigned from = 0) const { size_t i = s.find(c, from); return i == std::string::npos ? -1 : (int)i; }
    int indexOf(const String &c, unsigned from = 0) const { return indexOf(c.c_str(), from); }
    int lastIndexOf(char c) const { size_t i = s.rfind(c); return i == std::string::npos ? -1 : (int)i; }
    long toInt() const { return atol(s.c_str()); }
    float toFloat() const { return (float)atof(s.c_str()); }
    double toDouble() const { return atof(s.c_str()); }
    void toLowerCase() { for (auto &c : s) c = (char)tolower((unsigned char)c); }
    void toUpperCase() { for (auto &c : s) c = (char)toupper((unsigned char)c); }
    void replace(const char *a, const char *b) { size_t p = 0, n = strlen(a); if (!n) return; while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, n, b); p += strlen(b); } }
    void remove(unsigned i) { if (i < s.size()) s.erase(i); }
    void remove(unsigned i, unsigned n) { if (i < s.size()) s.erase(i, n); }
    void reserve(unsigned) {}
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
    size_t printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)))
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
    size_t print(const char *s) { return write(s); }
    size_t print(const String &s) { return write(s.c_str()); }
    size_t print(int v) { return printf("%d", v); }
    size_t print(char c) { return write((uint8_t)c); }
    size_t println(const char *s) { size_t n = write(s); return n + write((const uint8_t *)"\r\n", 2); }
    size_t println(const String &s) { return println(s.c_str()); }
    size_t println(int v) { return printf("%d\r\n", v); }
    size_t println() { return write((const uint8_t *)"\r\n", 2); }
};

class Stream : public Print {
public:
    virtual int available() { return 0; }
    virtual int read() { return -1; }
    virtual int peek() { return -1; }
    virtual void flush() {}
    virtual int availableForWrite() { return 4096; }
};

class HostSerial : public Stream {
public:
    void begin(unsigned long) {}
    void setTxTimeoutMs(uint32_t) {}
    size_t write(uint8_t c) override { return 1; }
    size_t write(const uint8_t *b, size_t n) override { return n; }
    using Print::write;
    operator bool() const { return true; }
};
extern HostSerial Serial;

class HWCDC {
public:
    static bool isPlugged();
    static bool isConnected();
};

#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>   /* by the include path: test/host/usb_sim has its own */
