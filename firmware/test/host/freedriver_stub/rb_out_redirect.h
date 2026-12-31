#pragma once
// freedriver_ask_test: what freedriver.cpp tells the phone, kept for the test to read.
#include <Arduino.h>
#include <string>
struct Heard : public Print {
    std::string all;
    size_t write(uint8_t c) override { all += (char)c; return 1; }
};
extern Heard g_said;
#define Serial g_said
