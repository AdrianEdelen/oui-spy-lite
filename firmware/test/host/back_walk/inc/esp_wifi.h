#pragma once
#include "esp_system.h"
typedef enum { WIFI_MODE_NULL = 0, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA } wifi_mode_t;
typedef enum { WIFI_SECOND_CHAN_NONE = 0, WIFI_SECOND_CHAN_ABOVE, WIFI_SECOND_CHAN_BELOW } wifi_second_chan_t;
typedef enum { WIFI_IF_STA = 0, WIFI_IF_AP } wifi_interface_t;
typedef int wifi_phy_rate_t;
#define WIFI_PHY_RATE_LORA_250K 0x29
typedef struct { uint8_t primary; } wifi_ap_record_t;
typedef struct { int dummy; } wifi_promiscuous_pkt_t;
typedef int wifi_promiscuous_pkt_type_t;
static inline esp_err_t esp_wifi_get_mode(wifi_mode_t *m) { if (m) *m = WIFI_MODE_NULL; return 0; }
static inline esp_err_t esp_wifi_get_channel(uint8_t *p, wifi_second_chan_t *s) { if (p) *p = 1; if (s) *s = WIFI_SECOND_CHAN_NONE; return 0; }
static inline esp_err_t esp_wifi_set_channel(uint8_t, wifi_second_chan_t) { return 0; }
static inline esp_err_t esp_wifi_get_mac(wifi_interface_t, uint8_t *m) { for (int i = 0; i < 6; ++i) m[i] = (uint8_t)(0x10 + i); return 0; }
