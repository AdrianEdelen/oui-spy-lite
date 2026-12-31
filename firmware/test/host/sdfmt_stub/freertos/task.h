// Host stand-in (test/host only): the card's task takes turns with the loop (sd_fmt_card_test.cpp).
#pragma once
#include "freertos/FreeRTOS.h"
typedef void *TaskHandle_t;
BaseType_t xTaskCreatePinnedToCore(void (*f)(void *), const char *name, uint32_t stack, void *arg, uint32_t prio, TaskHandle_t *h, int core);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t h);
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t h);
