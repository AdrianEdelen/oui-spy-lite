// Host stand-in (test/host only): the bare bus, as much of it as sd_fmt.cpp uses (end_run); the card is the test's.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#define portMAX_DELAY 0xffffffffu
typedef struct { int clock_speed_hz, spics_io_num, queue_size; } spi_device_interface_config_t;
typedef struct { size_t length; const void *tx_buffer; void *rx_buffer; } spi_transaction_t;
typedef void *spi_device_handle_t;
esp_err_t spi_bus_add_device(int host, const spi_device_interface_config_t *c, spi_device_handle_t *out);
esp_err_t spi_bus_remove_device(spi_device_handle_t d);
esp_err_t spi_device_acquire_bus(spi_device_handle_t d, uint32_t ticks);
void spi_device_release_bus(spi_device_handle_t d);
esp_err_t spi_device_polling_transmit(spi_device_handle_t d, spi_transaction_t *t);
