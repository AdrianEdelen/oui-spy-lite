/* usb_sim: FreeRTOS's names on sim.cpp's tasks */
#pragma once
#include <stddef.h>
#include <stdint.h>

struct SimTask;
struct SimSem;
struct SimStream;
typedef SimTask *TaskHandle_t;
typedef SimSem *SemaphoreHandle_t;
typedef SimStream *StreamBufferHandle_t;
typedef void *QueueHandle_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY 0xffffffffu
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(x) ((uint32_t)(x))

BaseType_t xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *out,
                                   BaseType_t core);
void vTaskDelete(TaskHandle_t t);
void vTaskDelay(TickType_t t);
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
TickType_t xTaskGetTickCount(void);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t t);
BaseType_t xTaskNotifyGive(TaskHandle_t t);

SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
void vSemaphoreDelete(SemaphoreHandle_t s);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t t);
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s);

StreamBufferHandle_t xStreamBufferCreate(size_t size, size_t trigger);
void vStreamBufferDelete(StreamBufferHandle_t b);
size_t xStreamBufferSend(StreamBufferHandle_t b, const void *p, size_t n, TickType_t t);
size_t xStreamBufferReceive(StreamBufferHandle_t b, void *p, size_t n, TickType_t t);
