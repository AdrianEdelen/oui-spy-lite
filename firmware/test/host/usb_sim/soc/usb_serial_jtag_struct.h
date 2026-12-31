/* usb_sim: the bits that join the S3's USB pins to USB Serial/JTAG */
#pragma once
#include <stdint.h>
typedef struct {
    struct {
        uint32_t phy_sel : 1, pad_pull_override : 1, dp_pullup : 1, usb_pad_enable : 1;
    } conf0;
} usb_serial_jtag_dev_t;
extern volatile usb_serial_jtag_dev_t USB_SERIAL_JTAG;
