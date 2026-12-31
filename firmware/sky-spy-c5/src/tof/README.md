# tof/

Pololu's Arduino libraries for ST's time-of-flight sensors, version 1.3.1, unchanged:

- `VL53L0X.h`, `VL53L0X.cpp` from https://github.com/pololu/vl53l0x-arduino (M5Stack's ToF unit)
- `VL53L1X.h`, `VL53L1X.cpp` from https://github.com/pololu/vl53l1x-arduino (M5Stack's ToF4M unit)

`../grove.cpp` reads both on the Grove port.

Their licences are in `LICENSE-VL53L0X.txt` and `LICENSE-VL53L1X.txt`: Pololu's MIT terms, plus
ST's BSD 3-clause terms for the parts taken from ST's API, which both files quote in full.
