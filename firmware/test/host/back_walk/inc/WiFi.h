#pragma once
#include "esp_wifi.h"
#define WL_CONNECTED 3
#define WL_DISCONNECTED 6
#define WL_IDLE_STATUS 0
#define WIFI_STA WIFI_MODE_STA
#define WIFI_AP WIFI_MODE_AP
#define WIFI_OFF WIFI_MODE_NULL
class IPAddress {
public:
    IPAddress() {}
    IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : v{a, b, c, d} {}
    String toString() const { char t[20]; snprintf(t, sizeof t, "%d.%d.%d.%d", v[0], v[1], v[2], v[3]); return String(t); }
    uint8_t operator[](int i) const { return v[i]; }
    operator uint32_t() const { return (uint32_t)v[0] | v[1] << 8 | v[2] << 16 | (uint32_t)v[3] << 24; }
    uint8_t v[4] = { 0, 0, 0, 0 };
};
class WiFiClass {
public:
    int status() { return WL_DISCONNECTED; }
    bool isConnected() { return false; }
    String SSID() { return String(""); }
    String softAPSSID() { return String("OUI-SPY-RECON"); }
    int RSSI() { return 0; }
    IPAddress localIP() { return IPAddress(); }
    IPAddress softAPIP() { return IPAddress(192, 168, 4, 1); }
    String macAddress() { return String("10:11:12:13:14:15"); }
    wifi_mode_t getMode() { return WIFI_MODE_NULL; }
    bool mode(wifi_mode_t) { return true; }
    void disconnect(bool = false, bool = false) {}
    int scanComplete() { return -2; }
    uint8_t channel() { return 1; }
};
extern WiFiClass WiFi;
