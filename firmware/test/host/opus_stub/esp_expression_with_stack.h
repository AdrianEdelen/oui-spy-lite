// talk_opus_test's: what is to run on another stack runs on the thread's own, and the stack it was given is looked at.
#pragma once
#include <cstddef>
#include "freertos/semphr.h"
typedef void (*shared_stack_function)(void);
void esp_execute_shared_stack_function(SemaphoreHandle_t lock, void *stack, size_t stack_size, shared_stack_function function);
