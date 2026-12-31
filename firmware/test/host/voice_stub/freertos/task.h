#pragma once
#include "freertos/FreeRTOS.h"
int xTaskCreatePinnedToCore(void (*f)(void *), const char *name, uint32_t stack, void *arg, unsigned prio, TaskHandle_t *t, int core);
void vTaskDelete(TaskHandle_t);
void vTaskDelay(TickType_t);
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t);
