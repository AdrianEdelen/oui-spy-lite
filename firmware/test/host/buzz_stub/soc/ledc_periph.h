// buzz_test's soc/ledc_periph.h: the LEDC's first output signal in the GPIO matrix.
#pragma once
#include <cstdint>
typedef struct { uint32_t sig_out0_idx; } ledc_signal_conn_t;
extern const ledc_signal_conn_t ledc_periph_signal[1];
