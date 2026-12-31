/**
 * mac_privacy.cpp - the C5's Wi-Fi addresses, new at random each start. See mac_privacy.h.
 *
 * The scanner sends on Wi-Fi only for TALK (ESP-NOW from the station interface); every other use
 * of the radio here only listens. TALK's frames went out from the chip's factory address, the
 * same every day, which anyone could log and follow. The Wi-Fi driver reads its addresses
 * through esp_read_mac as it starts, and the link wraps that call (platformio.ini,
 * -Wl,--wrap=esp_read_mac): the station and soft-AP addresses it gets are this start's own,
 * locally administered and unicast, made from a secret kept in NVS, a count of starts and the
 * RNG, so no two starts share one and none can be worked out from another (the Recon's S3 does
 * the same for its mesh, mesh.cpp). Bluetooth's address is not touched: the BLE scans already
 * come from their own private address (ble_scan.cpp).
 */
#include "mac_privacy.h"

#include <Preferences.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>
#include <string.h>

#define MAC_NVS "c5mac"

static uint8_t s_sta[6], s_ap[6];
static bool s_random;

extern "C" esp_err_t __real_esp_read_mac(uint8_t *mac, esp_mac_type_t type);
extern "C" esp_err_t __wrap_esp_read_mac(uint8_t *mac, esp_mac_type_t type)
{
    if (s_random && mac && (type == ESP_MAC_WIFI_STA || type == ESP_MAC_WIFI_SOFTAP)) {
        memcpy(mac, type == ESP_MAC_WIFI_STA ? s_sta : s_ap, 6);
        return ESP_OK;
    }
    return __real_esp_read_mac(mac, type);
}

void mac_privacy_boot(void)
{
    uint8_t seed[32], h[32], in[32 + 4 + 8];
    bool have = false;
    uint32_t n = 0;
    Preferences p;
    if (p.begin(MAC_NVS, false)) {
        have = p.getBytes("seed", seed, sizeof seed) == sizeof seed;
        n = p.getUInt("n", 0) + 1;
        p.putUInt("n", n);
        p.end();
    }
    if (!have) esp_fill_random(seed, sizeof seed);   /* (the first start: the seed is made later, radio on) */
    uint32_t r[2] = { esp_random(), esp_random() };
    memcpy(in, seed, 32);
    memcpy(in + 32, &n, 4);
    memcpy(in + 36, r, 8);
    mbedtls_sha256(in, sizeof in, h, 0);
    memcpy(s_sta, h, 6);
    memcpy(s_ap, h + 6, 6);
    s_sta[0] = (uint8_t)((s_sta[0] & 0xFC) | 0x02);  /* locally administered, unicast */
    s_ap[0] = (uint8_t)((s_ap[0] & 0xFC) | 0x02);
    if (memcmp(s_sta, s_ap, 6) == 0) s_ap[5] ^= 0x01;
    s_random = true;                                  /* (Wi-Fi not up yet: it reads them as it starts) */
    memset(seed, 0, sizeof seed);
    memset(h, 0, sizeof h);
    memset(in, 0, sizeof in);
}

void mac_privacy_seed(void)
{
    Preferences p;
    if (!p.begin(MAC_NVS, false)) return;
    if (!p.isKey("seed")) {
        uint8_t seed[32];
        esp_fill_random(seed, sizeof seed);
        p.putBytes("seed", seed, sizeof seed);
        memset(seed, 0, sizeof seed);
    }
    p.end();
}

void mac_privacy_fresh(uint8_t out[6])
{
    uint8_t f[6] = { 0 };
    __real_esp_read_mac(f, ESP_MAC_WIFI_STA);
    for (int t = 0; t < 8; ++t) {
        esp_fill_random(out, 6);
        out[0] = (uint8_t)((out[0] & 0xFC) | 0x02);  /* locally administered, unicast */
        if (memcmp(out, s_sta, 6) && memcmp(out, s_ap, 6) && memcmp(out, f, 6) &&
            (out[1] | out[2] | out[3] | out[4] | out[5]))
            return;
    }
    out[5] ^= 0x5a;                                   /* (eight draws equal to one of three: not in this world) */
}

void mac_privacy_sta(uint8_t out[6])
{
    if (s_random) memcpy(out, s_sta, 6);
    else __real_esp_read_mac(out, ESP_MAC_WIFI_STA);
}

int mac_privacy_now(uint8_t out[6])
{
    uint8_t f[6];
    if (__real_esp_read_mac(f, ESP_MAC_WIFI_STA) != ESP_OK || esp_wifi_get_mac(WIFI_IF_STA, out) != ESP_OK) return -1;
    return memcmp(out, f, 6) != 0 ? 1 : 0;            /* what the radio has, not what was meant */
}
