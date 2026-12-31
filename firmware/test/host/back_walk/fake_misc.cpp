// test/host/back_walk: stand-ins for what the screens read of the board (its objects, the phone's link, the
// card, the battery), the BLUE modes' registry (blue_modes/src/mode_manager.cpp needs NimBLE and the Wi-Fi
// driver), the MCP log, the fleet key, and the sound key's session, which moves as the board's does when
// its screen gives, takes, stops, accepts or declines. Weak: a file built later that defines one wins.
#include "shell.h"
#include "esp_system.h"
#include "WiFi.h"
#include "rb_gps.h"
#include "rb_mcp.h"
#include "rb_mesh.h"
#include "c5_coscan.h"
#include "skey_link.h"
#include "mode_iface.h"
#include <cstring>

#define W __attribute__((weak))

EspClass ESP;
WiFiClass WiFi;
extern "C" const char FW_BUILD[] = "Dec  8 2026 16:00:00";
extern "C" const uint32_t FW_BUILD_UNIX = 1796400000u;

W const char *rb_ble_state(void) { return "connected"; }
W GpsUse gpsUse() { return GPS_USE_PHONE; }
W int sdlog_card(void) { return 2; }
static batt_t s_batt;
W const batt_t *coscan_batt(void)
{
    s_batt.state = BATT_DISCHARGING;
    s_batt.pct = 87;
    s_batt.mv = 3990;
    return &s_batt;
}

/* ---------------------------------------------------------------- the BLUE modes (names only) */
namespace {
const ModeDef kHostModes[] = {
    { "detector", "DETECTOR", "BLE alert tool for specific devices", nullptr, nullptr, nullptr },
    { "foxhunter", "FOXHUNTER", "RSSI proximity tracker", nullptr, nullptr, nullptr },
    { "pcap", "PCAP", "Passive WiFi packet capture (Wireshark-ready)", nullptr, nullptr, nullptr },
    { "skyspy", "SKY SPY", "Drone Remote ID monitor", nullptr, nullptr, nullptr },
    { "blesniff", "BLE SNIFF", "Passive BLE advertising capture (Wireshark-ready)", nullptr, nullptr, nullptr },
    { "axeoff", "AXEOFF", "Headless Axon detector (beep-only)", nullptr, nullptr, nullptr },
    { "flock-wifi", "FLOCK-YOU WIFI", "Promiscuous 2.4GHz surveillance sniffer", nullptr, nullptr, nullptr },
    { "mesh", "MESH NODE", "OUI-SPY Mesh relay / home node, no scanning", nullptr, nullptr, nullptr },
};
int gHostActive = -1;
}
namespace ModeManager {
W void begin() { gHostActive = -1; }
W void tick() {}
W int count() { return (int)(sizeof kHostModes / sizeof kHostModes[0]); }
W const ModeDef &at(int i) { return kHostModes[i < 0 || i >= count() ? 0 : i]; }
W int activeIndex() { return gHostActive; }
W void activate(int i) { gHostActive = i; }
W void deactivate() { gHostActive = -1; }
W void releaseRadios() {}
}

/* ---------------------------------------------------------------- MCP's log (SETTINGS > MCP) */
static rb_mcp_call_t s_calls[8];
static int s_ncalls;
W bool rb_mcp_on(void) { return true; }
W uint32_t rb_mcp_total(void) { return 42; }
W uint32_t rb_mcp_gen(void) { return (uint32_t)s_ncalls; }
W int rb_mcp_calls(const rb_mcp_call_t **out)
{
    if (!s_ncalls) {
        static const struct { const char *w; uint8_t src; bool ok; uint32_t ago; } k[] = {
            { "recon_status", RBM_SRC_USB, true, 4000 },
            { "recon_command wd on", RBM_SRC_USB, true, 15000 },
            { "recon_read dets 20", RBM_SRC_BLE, true, 70000 },
            { "set_theme 7", RBM_SRC_USB, false, 200000 },
            { "recon_command fox target probe AA:BB:CC:DD:EE:FF", RBM_SRC_BLE, true, 400000 },
            { "grove_sensors", RBM_SRC_USB, true, 4000000 },
        };
        for (auto &e : k) {
            rb_mcp_call_t &c = s_calls[s_ncalls++];
            c.ms = millis() - e.ago;
            c.src = e.src;
            c.ok = e.ok;
            strncpy(c.what, e.w, sizeof c.what - 1);
        }
    }
    *out = s_calls;
    return s_ncalls;
}

/* ---------------------------------------------------------------- the fleet key (made up) */
W bool rbmesh_key_set(void) { return true; }
W void rbmesh_key_fp(char out[9]) { strcpy(out, "1A2B3C4D"); }

/* ---------------------------------------------------------------- the sound key's session */
skl_status_t g_skl;                          /* world.cpp starts one in a phase; the screen moves it */
static void skl_moved(void) { g_skl.seq++; }
W void skl_status(skl_status_t *out) { *out = g_skl; }
W bool skl_running(void) { return g_skl.phase != SKL_NONE && g_skl.phase != SKL_DONE; }
static void skl_start(bool give, uint8_t phase)
{
    uint32_t seq = g_skl.seq;
    memset(&g_skl, 0, sizeof g_skl);
    g_skl.seq = seq;
    g_skl.give = give;
    g_skl.phase = phase;
    g_skl.hears = true;
    g_skl.channel = 4;
    g_skl.level = -52;
    g_skl.leftS = 60;
    strcpy(g_skl.fp, "1A2B3C4D");
    skl_moved();
}
W bool skl_give(const char **why)
{
    if (why) *why = NULL;
    skl_start(true, SKL_G_BEEP);
    return true;
}
W bool skl_take(const char **why)
{
    if (why) *why = NULL;
    skl_start(false, SKL_T_LISTEN);
    return true;
}
W void skl_stop(void)
{
    uint32_t seq = g_skl.seq;
    memset(&g_skl, 0, sizeof g_skl);
    g_skl.seq = seq + 1;
}
W bool skl_accept(const char **why)
{
    if (why) *why = NULL;
    g_skl.phase = SKL_DONE;
    g_skl.joined = true;
    skl_moved();
    return true;
}
W void skl_decline(void)
{
    g_skl.phase = SKL_DONE;
    skl_moved();
}
W bool skl_press(void)
{
    if (g_skl.phase == SKL_G_PRESS) g_skl.phase = SKL_G_SEND;
    if (g_skl.phase == SKL_T_PRESS) g_skl.phase = SKL_T_KEY;
    skl_moved();
    return true;
}
W void skl_tick(void) {}
