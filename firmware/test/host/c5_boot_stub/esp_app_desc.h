#pragma once
#include <stdint.h>
typedef struct {
    char version[32];
    char project_name[32];
    char time[16];
    char date[16];
    uint8_t app_elf_sha256[32];
} esp_app_desc_t;
