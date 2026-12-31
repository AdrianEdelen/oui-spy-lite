/* usb_sim: the bits that say whose the S3's USB pins are */
#pragma once
#include <stdint.h>
typedef struct {
    struct {
        uint32_t sw_usb_phy_sel : 1, sw_hw_usb_phy_sel : 1;
    } usb_conf;
} rtc_cntl_dev_t;
extern volatile rtc_cntl_dev_t RTCCNTL;
