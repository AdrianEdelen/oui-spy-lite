#pragma once
#include <cstdlib>
#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_SPIRAM (1 << 10)
inline void *heap_caps_calloc(size_t c, size_t n, unsigned) { return calloc(c, n); }
