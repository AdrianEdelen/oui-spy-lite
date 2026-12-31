/*
 * Mesh Node: the Recon as a plain OUI-SPY Mesh node, nothing else on the
 * radio. Use it for a home node on the dashboard's USB, or a relay that
 * extends the fleet. The mesh itself (lib/oui_mesh) runs alongside every
 * mode; this one just leaves it the whole radio (and the channel heal).
 */
#include "rb_config.h"
#if RB_MODE_MESHNODE
#include <Arduino.h>
#include <WiFi.h>
#include "modes.h"

void meshnode_setup()
{
    ouispy_mode_preamble("MESH NODE");
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    Serial.println("[MESH NODE] radio left to the OUI-SPY Mesh (set it up in the MESH app)");
}
void meshnode_loop() {}
void meshnode_stop() {}

#endif // RB_MODE_MESHNODE
