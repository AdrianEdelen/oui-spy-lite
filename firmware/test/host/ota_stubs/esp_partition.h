// Host stand-in for ESP-IDF's partition calls (test/host/mesh_ota_test.cpp only): a partition is one
// simulated board's flash, the test's to read and write.
#pragma once
#include <cstddef>
#include <cstdint>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1

typedef struct {
    const char *label;
    uint32_t size;
    int board;          // host only: whose flash
    uint32_t address;   // where it starts in flash
} esp_partition_t;

esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n);
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n);
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n);
