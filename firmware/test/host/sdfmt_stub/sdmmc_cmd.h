// Host stand-in (test/host only): ESP-IDF 4.4's SD card types, as much of them as sd_fmt.cpp uses.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct {
    uint32_t opcode, arg;
    uint32_t response[4];
    void *data;
    size_t datalen, blklen;
    int flags;
    esp_err_t error;
    int timeout_ms;
} sdmmc_command_t;
#define SCF_CMD_ADTC 0x0010
#define SCF_CMD_READ 0x0040
#define SCF_RSP_R1 0x1C00
typedef struct {
    int slot, max_freq_khz;
    esp_err_t (*set_card_clk)(int slot, uint32_t khz);
    esp_err_t (*do_transaction)(int slot, sdmmc_command_t *c);
} sdmmc_host_t;
typedef struct { int mfg_id, oem_id; char name[8]; int revision, serial, date; } sdmmc_cid_t;
typedef struct { int capacity; } sdmmc_csd_t;
typedef struct {
    sdmmc_host_t host;
    uint32_t ocr;
    sdmmc_cid_t cid;
    sdmmc_csd_t csd;
    uint32_t is_mem : 1;
} sdmmc_card_t;
esp_err_t sdmmc_card_init(const sdmmc_host_t *host, sdmmc_card_t *card);
esp_err_t sdmmc_get_status(sdmmc_card_t *card);
esp_err_t sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t lba, size_t n);
