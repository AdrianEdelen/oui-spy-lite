// Host stand-in for ESP-IDF's Wi-Fi header (test/host only): the types rb_hooks.h names, for a
// test that builds a file including it (dash_drone_test: rb_dash.cpp). Nothing here runs.
#pragma once
#include <cstdint>

typedef int esp_err_t;
typedef enum { WIFI_SECOND_CHAN_NONE = 0, WIFI_SECOND_CHAN_ABOVE, WIFI_SECOND_CHAN_BELOW } wifi_second_chan_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
void vTaskDelay(TickType_t);
void delay(unsigned long);
