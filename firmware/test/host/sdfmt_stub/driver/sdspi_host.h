// Host stand-in (test/host only): the SPI host's calls sd_fmt.cpp makes; the test is the host and the card.
#pragma once
#include "driver/gpio.h"
#include "sdmmc_cmd.h"
typedef int sdspi_dev_handle_t;
#define SPI2_HOST 1
typedef struct { int host_id; gpio_num_t gpio_cs; } sdspi_device_config_t;
#define SDSPI_DEVICE_CONFIG_DEFAULT() { SPI2_HOST, 13 }
#define SDSPI_HOST_DEFAULT() { SPI2_HOST, 20000, sdspi_host_set_card_clk, sdspi_host_do_transaction }
esp_err_t sdspi_host_init_device(const sdspi_device_config_t *dev, sdspi_dev_handle_t *out);
esp_err_t sdspi_host_remove_device(sdspi_dev_handle_t h);
esp_err_t sdspi_host_do_transaction(int slot, sdmmc_command_t *c);
esp_err_t sdspi_host_set_card_clk(int slot, uint32_t khz);
