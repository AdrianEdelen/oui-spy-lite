// buzz_test's soc/gpio_reg.h: GPIO0-31's output enable, as rb_led.cpp reads it to see whether a mode made
// the board's LED pin an output again (the model's pins, buzz_test.cpp).
#pragma once
#include <cstdint>
uint32_t buzz_gpio_enable(void);
#define GPIO_ENABLE_REG 0
#define REG_READ(r) ((void)(r), buzz_gpio_enable())
#ifndef BIT
#define BIT(n) (1u << (n))
#endif
