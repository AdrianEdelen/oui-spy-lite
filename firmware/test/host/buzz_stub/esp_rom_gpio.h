// buzz_test's esp_rom_gpio.h (a build with RB_DOOM): a pin put on a peripheral's output signal, over the
// test's GPIO matrix (buzz_test.cpp).
#pragma once
#include <cstdint>
void esp_rom_gpio_connect_out_signal(uint32_t gpio, uint32_t sig, bool out_inv, bool oen_inv);
