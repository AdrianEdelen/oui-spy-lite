/* usb_sim: of the mesh, what usb_host_link.cpp hands it */
#pragma once
#include <stdint.h>
bool meshInjectUsbFrame(const uint8_t *frame, uint8_t len, int8_t rssi, uint8_t ch);
