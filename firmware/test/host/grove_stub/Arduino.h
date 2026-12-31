// Host stand-in for the parts of the Arduino core sky-spy-c5's grove.cpp uses (test/host/grove_bus_test.cpp):
// a clock the test moves (delay() moves it too), the C5's USB console and its link to the S3 (Serial0), kept.
#pragma once
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

typedef bool boolean;   // Pololu's ToF libraries (sky-spy-c5/src/tof) use Arduino's names
typedef uint8_t byte;

extern uint32_t g_ms;
extern uint32_t g_us;   // what a bus transfer took past the last whole millisecond (Wire.h's stand-in)
static inline uint32_t millis(void) { return g_ms; }
static inline uint32_t micros(void) { return g_ms * 1000u + g_us; }
static inline void delay(uint32_t ms) { g_ms += ms; }
static inline void delayMicroseconds(uint32_t us)
{
    g_us += us;
    g_ms += g_us / 1000;
    g_us %= 1000;
}

// The port's two lines as plain pins (grove.cpp frees a held bus with them): Arduino-ESP32's mode
// values; the test decides what each line reads (grove_bus_test.cpp: who drives it, who pulls it).
#define INPUT 0x01
#define OUTPUT 0x03
#define PULLUP 0x04
#define INPUT_PULLUP 0x05
#define PULLDOWN 0x08
#define INPUT_PULLDOWN 0x09
#define OPEN_DRAIN 0x10
#define OUTPUT_OPEN_DRAIN 0x13
#define LOW 0
#define HIGH 1
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t val);
int digitalRead(uint8_t pin);

struct HostPort {
    std::vector<uint8_t> out;
    int room = 4096;   // what the port takes without a wait
    size_t write(const uint8_t *b, size_t n)
    {
        out.insert(out.end(), b, b + n);
        return n;
    }
    int availableForWrite() { return room; }
    size_t printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)))
    {
        char b[512];
        va_list a;
        va_start(a, fmt);
        int n = vsnprintf(b, sizeof b, fmt, a);
        va_end(a);
        if (n > 0) write((const uint8_t *)b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
        return n > 0 ? (size_t)n : 0;
    }
    size_t println(const char *s) { return printf("%s\n", s); }
};
extern HostPort Serial, Serial0;
