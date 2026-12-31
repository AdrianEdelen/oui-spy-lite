/* usb_sim: the screens' stand-in for the Arduino core, with this folder's FreeRTOS, and a chip that restarts */
#pragma once
#include "../back_walk/inc/Arduino.h"

struct SimEsp {
    void restart();
};
extern SimEsp ESP;
