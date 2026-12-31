// The shared stand-in for the Arduino core and what sd_fmt.cpp takes from it beyond that (test/host only).
#pragma once
#include "../stubs/Arduino.h"
#include "../stubs/esp_random.h"

void delay(uint32_t ms);
