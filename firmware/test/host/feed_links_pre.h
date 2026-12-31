/* feed_links_test: rb_out.cpp waits with delay(), which test/host/stubs/Arduino.h leaves out (the test keeps time). */
#pragma once
#include <stdint.h>
void delay(uint32_t ms);
