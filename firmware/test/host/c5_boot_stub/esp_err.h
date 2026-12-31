#pragma once
/* Host stand-ins for c5_boot_test.cpp: the parts of ESP-IDF that lib/recon_shell/src/link_ota.h uses,
 * with ESP-IDF's own error codes (esp_err.h, esp_ota_ops.h). */
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK                             0
#define ESP_FAIL                           -1
#define ESP_ERR_INVALID_ARG                0x102
#define ESP_ERR_NOT_FOUND                  0x105
#define ESP_ERR_OTA_BASE                   0x1500
#define ESP_ERR_OTA_PARTITION_CONFLICT     (ESP_ERR_OTA_BASE + 0x01)
#define ESP_ERR_OTA_VALIDATE_FAILED        (ESP_ERR_OTA_BASE + 0x03)
#define ESP_ERR_OTA_ROLLBACK_FAILED        (ESP_ERR_OTA_BASE + 0x05)
#define ESP_ERR_OTA_ROLLBACK_INVALID_STATE (ESP_ERR_OTA_BASE + 0x06)
