#pragma once
#include "esp_system.h"
static inline esp_err_t nvs_flash_deinit(void) { return 0; }
static inline esp_err_t nvs_flash_erase(void) { return 0; }
static inline esp_err_t nvs_flash_init(void) { return 0; }
typedef struct { size_t used_entries, free_entries, total_entries, namespace_count; } nvs_stats_t;
static inline esp_err_t nvs_get_stats(const char *, nvs_stats_t *s) { s->used_entries = 300; s->free_entries = 400; s->total_entries = 700; s->namespace_count = 20; return 0; }
