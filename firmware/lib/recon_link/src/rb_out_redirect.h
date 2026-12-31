/*
 * rb_out_redirect.h - include after <Arduino.h> in a file whose Serial
 * output should reach the Bluetooth console too (see rb_out.h). Code that
 * means the USB port alone writes ::Serial.
 */
#pragma once

#include <Arduino.h>
#include "rb_out.h"

#define Serial rb_out
