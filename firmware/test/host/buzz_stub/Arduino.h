// buzz_test's Arduino core: what rb_buzz.cpp uses of it. The LEDC calls are Arduino-ESP32 2.0.17's own
// (cores/esp32/esp32-hal-ledc.c), written in buzz_test.cpp over its LEDC model, so the gate meets the
// core's quirks as the board does (ledcWriteTone writes half on itself; ledcAttachPin keeps the duty it
// reads; ledcWrite turns an all-ones duty into full on).
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "driver/ledc.h"

#define ESP_ARDUINO_VERSION_MAJOR 2
#define LOW 0
#define HIGH 1
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))

uint32_t millis(void);
uint32_t ledcSetup(uint8_t chan, uint32_t freq, uint8_t bit_num);
void ledcWrite(uint8_t chan, uint32_t duty);
uint32_t ledcWriteTone(uint8_t chan, uint32_t freq);
void ledcAttachPin(uint8_t pin, uint8_t chan);
void ledcDetachPin(uint8_t pin);
void digitalWrite(uint8_t pin, uint8_t val);
void pinMode(uint8_t pin, uint8_t mode);
