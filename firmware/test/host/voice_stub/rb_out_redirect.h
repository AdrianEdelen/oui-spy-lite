// piezo_voice_test's console: what is printed is kept.
#pragma once
#include <cstdarg>
#include <cstdio>
#include <string>
struct Said {
    std::string s;
    void printf(const char *f, ...) __attribute__((format(printf, 2, 3)))
    {
        char b[1024];
        va_list a;
        va_start(a, f);
        vsnprintf(b, sizeof b, f, a);
        va_end(a);
        s += b;
    }
    void print(const char *t) { s += t; }
    void println(const char *t) { s += t; s += '\n'; }
};
extern Said Serial;
