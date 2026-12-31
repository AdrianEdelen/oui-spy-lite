/* usb_sim: the heap, with a PSRAM that can be full */
#pragma once
#include <stddef.h>
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_DMA 4
#define MALLOC_CAP_INTERNAL 8
#define MALLOC_CAP_DEFAULT 16
void *heap_caps_malloc(size_t n, unsigned caps);
void *heap_caps_calloc(size_t a, size_t n, unsigned caps);
static inline void heap_caps_free(void *p) { free(p); }
static inline size_t heap_caps_get_free_size(unsigned) { return 1 << 20; }
