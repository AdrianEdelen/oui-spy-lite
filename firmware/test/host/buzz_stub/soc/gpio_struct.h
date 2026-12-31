// buzz_test's soc/gpio_struct.h: the GPIO matrix's output selection, which signal drives each pin.
#pragma once
#include <cstdint>
typedef struct {
    struct { uint32_t func_sel; } func_out_sel_cfg[49];
} gpio_dev_t;
extern gpio_dev_t GPIO;
