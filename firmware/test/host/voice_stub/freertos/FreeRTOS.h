// piezo_voice_test's FreeRTOS: one task beside the test, turn about with it.
#pragma once
#include <cstdint>
typedef void *TaskHandle_t;
typedef uint32_t TickType_t;
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
