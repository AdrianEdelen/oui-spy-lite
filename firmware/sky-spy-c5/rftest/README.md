# rftest: Espressif's RF test library for the ESP32-C5

SIGGEN (the scanner's test mode, `../src/siggen.c`) sends through Espressif's RF test
(certification) API, `esp_phy_cert_test.h`. ESP-IDF builds it into an app when
`CONFIG_ESP_PHY_ENABLE_CERT_TEST` is set; the Arduino core's prebuilt libraries are built
without it, so the three archives it needs are kept here:

| file | md5 |
|---|---|
| `librftest.a` | e46975737193c0dfbd736e2f0c99da4d |
| `librfate.a` | 9943b11d34268a634d74b3770d122b54 |
| `libbttestmode.a` | 325f77764d93bb99bf7110e0e82a563d (as shipped: a2da3996694b811206ba5125a0f88f95) |

`libbttestmode.a` defines three functions under the names of ESP-IDF's 802.15.4 driver,
which the scanner links for its Zigbee sniffing, so they are renamed in it (the library's
own 802.15.4 test code, never called here, keeps calling its own):

    riscv32-esp-elf-objcopy --redefine-sym ieee802154_mac_init=rftest_ieee802154_mac_init \
        --redefine-sym ieee802154_receive=rftest_ieee802154_receive \
        --redefine-sym ieee802154_transmit=rftest_ieee802154_transmit libbttestmode.a

They come from [esp-phy-lib](https://github.com/espressif/esp-phy-lib), `esp32c5/`, at
commit `3d57415af6e4c92eff2c4c3463e20a51d7340aba`: the commit ESP-IDF v5.5.4 pins, the
ESP-IDF of the Arduino core this image builds with (pioarduino 55.03.38-1, Arduino-ESP32
3.3.8). That commit's `libphy.a` and `libbtbb.a` are byte for byte the ones the Arduino core
links (md5 51166fb6f054a9e57211dfcfc1af62e9 and 211553eb25c3b171cf2e7b1e9f7605c5), so these
three match the PHY they call into. A new Arduino core means taking them again from the
commit its ESP-IDF pins, and checking those two md5s first.

Apache License 2.0 (`LICENSE`, as esp-phy-lib ships it).
