#pragma once
#include "Arduino.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
typedef enum { ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO, ESP_RST_USB, ESP_RST_JTAG } esp_reset_reason_t;
static inline esp_reset_reason_t esp_reset_reason(void) { return ESP_RST_POWERON; }
static inline void esp_restart(void) {}
static inline void esp_fill_random(void *b, size_t n) { for (size_t i = 0; i < n; ++i) ((unsigned char *)b)[i] = (unsigned char)(i * 37 + 11); }
static inline uint32_t esp_random(void) { return 0x12345678; }
class EspClass {
public:
    void restart() {}
    uint32_t getFreeHeap() { return 200000; }
    uint32_t getHeapSize() { return 320000; }
    uint32_t getMinFreeHeap() { return 150000; }
    uint32_t getFreePsram() { return 7000000; }
    uint32_t getPsramSize() { return 8388608; }
    const char *getSdkVersion() { return "v4.4.7"; }
    uint64_t getEfuseMac() { return 0x0A0B0C0D0E0FULL; }
    uint32_t getFlashChipSize() { return 16777216; }
    uint8_t getChipRevision() { return 2; }
    const char *getChipModel() { return "ESP32-S3"; }
    uint32_t getCpuFreqMHz() { return 240; }
};
extern EspClass ESP;
typedef void (*TaskFunction_t)(void *);
