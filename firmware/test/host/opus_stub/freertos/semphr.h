// talk_opus_test's: the one mutex a stack in PSRAM is gone over to with.
#pragma once
#include "FreeRTOS.h"
typedef void *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
