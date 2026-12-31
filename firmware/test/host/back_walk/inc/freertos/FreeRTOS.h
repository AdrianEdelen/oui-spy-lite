#pragma once
#include <cstdint>
typedef void *SemaphoreHandle_t;
typedef void *QueueHandle_t;
typedef void *TaskHandle_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY 0xffffffff
#define pdMS_TO_TICKS(x) (x)
#define portTICK_PERIOD_MS 1
static inline void vTaskDelay(int) {}
static inline void vTaskDelete(void *) {}
static inline SemaphoreHandle_t xSemaphoreCreateMutex() { return (void *)1; }
static inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutex() { return (void *)1; }
static inline SemaphoreHandle_t xSemaphoreCreateBinary() { return (void *)1; }
static inline int xSemaphoreTake(SemaphoreHandle_t, uint32_t) { return 1; }
static inline int xSemaphoreGive(SemaphoreHandle_t) { return 1; }
static inline int xSemaphoreTakeRecursive(SemaphoreHandle_t, uint32_t) { return 1; }
static inline int xSemaphoreGiveRecursive(SemaphoreHandle_t) { return 1; }
static inline QueueHandle_t xQueueCreate(int, int) { return (void *)1; }
static inline int xQueueSend(QueueHandle_t, const void *, uint32_t) { return 1; }
static inline int xQueueReceive(QueueHandle_t, void *, uint32_t) { return 0; }
static inline int xTaskCreatePinnedToCore(void (*)(void *), const char *, int, void *, int, TaskHandle_t *, int) { return 1; }
static inline TaskHandle_t xTaskGetCurrentTaskHandle() { return 0; }
