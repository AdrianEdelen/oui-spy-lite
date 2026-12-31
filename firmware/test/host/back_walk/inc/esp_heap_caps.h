#pragma once
#include <cstdlib>
#include <cstddef>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_DMA 4
#define MALLOC_CAP_INTERNAL 8
#define MALLOC_CAP_DEFAULT 16
static inline void *heap_caps_malloc(size_t n, unsigned) { return malloc(n); }
static inline void *heap_caps_calloc(size_t a, size_t n, unsigned) { return calloc(a, n); }
static inline void *heap_caps_realloc(void *p, size_t n, unsigned) { return realloc(p, n); }
static inline void heap_caps_free(void *p) { free(p); }
static inline size_t heap_caps_get_free_size(unsigned) { return 1 << 20; }
static inline size_t heap_caps_get_largest_free_block(unsigned) { return 1 << 20; }
static inline bool esp_ptr_dma_capable(const void *) { return false; }
