// Host stand-in for ESP-IDF's capability allocator (test/host only); the test decides
// when PSRAM runs out.
#pragma once
#include <cstddef>
#include <cstdint>

#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_SPIRAM (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)

void *heap_caps_malloc(size_t n, uint32_t caps);
void *heap_caps_calloc(size_t count, size_t n, uint32_t caps);
void heap_caps_free(void *p);
void *heap_caps_realloc(void *p, size_t n, uint32_t caps);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
