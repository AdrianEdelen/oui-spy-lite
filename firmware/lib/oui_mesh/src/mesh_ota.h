#pragma once
// Firmware updates over the ESP-NOW mesh (mesh_ota.cpp).
//
// The home stages an image (from the dashboard, over USB) in its spare OTA
// partition, then sends it to one remote at a time:
//   1. OFFER: a fleet-key-signed command (MESH_CMD_OTA_OFFER, wrapped in
//      MESH_CMD_TARGET) with the image size and SHA-256. Signing, replay
//      protection and addressing come from the command layer.
//   2. DATA: the image in 192-byte chunks as MESH_T_OTA frames, sealed with
//      the fleet key like every other frame.
//   3. STATE2 (v2 targets): the count of chunks the target has and the first
//      40 runs of chunks it is missing, twice a second while chunks come in,
//      every 2 s otherwise and at once on a POLL; the home resends what is
//      missing. (v1 targets take windows of 32 chunks and report each with
//      STATE.)
// The target checks the SHA-256 of everything it received against the signed
// offer, lets ESP-IDF validate the image, reports DONE, then boots it. The
// image it boots answers the home's polls for that session with DONE for a
// minute (its DONE before the restart may all have been lost). The new
// firmware only marks itself good once it has heard the home over the mesh or
// a command on its console (or, on the home or with the mesh off, after a
// minute of uptime); otherwise it restarts and the bootloader rolls back.
#include <Arduino.h>

#define MESH_CMD_OTA_OFFER 13   // payload: see mesh_ota.cpp otaOfferPayload

// Mesh hooks (mesh.cpp)
void meshOtaRx(const uint8_t* body, uint8_t len, const uint8_t* originMac, const uint8_t* rxHop);
// Command hook (main.cpp meshApplyCommand)
bool meshOtaOffer(const uint8_t* payload, uint16_t len);

// Home side, driven from the USB console (main.cpp)
bool otaStageBegin(uint32_t size, const uint8_t sha[32], String& err);
bool otaStageData(uint32_t offset, const uint8_t* data, uint16_t len, String& err);
bool otaStageEnd(String& err);
bool otaStaged(uint32_t& size);
#if defined(RB_QUAKE) && RB_QUAKE
// The spare slot for something else than an update: Quake 2 lays its game out there (app_doom.cpp). From the loop only.
// Taken: no update can be staged or received until it is given back; an image that waited there for `fwsend` is gone.
const char* otaSlotTake();          // nullptr: taken. Else why not, for the screen
void otaSlotGive();
#endif
#define OTA_STAGE_B64_MAX 4096      // max decoded bytes per fwdata64 line
bool otaStaging();                  // a console upload is going on (or ended within 30 s)
bool otaStageReceiving();           // true strictly while fwbegin..fwend is open (within 60 s inactivity)
void otaStageTick();                // drop abandoned staging upload after 60 s even if mesh is off
// Builds the signed offer payload for a target; the caller sends it.
uint16_t otaOfferPayload(const uint8_t target[3], uint8_t* out);
void otaSendBegin(const uint8_t target[3], uint16_t session);
void otaSendAbort();
bool otaOffering();          // offer sent, target hasn't answered yet
bool otaSelfInstall(String& err);   // a staged C5 image goes to the C5 instead (no restart)
bool otaStagedC5();                 // the staged image is for the Recon board's C5
bool otaStagedToC5(String& err);    // relay the staged C5 image to the C5 (c5_ota.h)
void otaPrintStatus();

// Both sides
void meshOtaTick();
bool meshOtaBusy();          // sending or receiving: keep the radio on the mesh
// Mark a freshly updated image good, or roll back. meshAlone: the mesh is
// off or paused (nothing to hear). otaConsoleHeard(): a console command came
// in since boot (USB or the phone app's Bluetooth console).
void otaRollbackTick(bool meshAlone);
void otaConsoleHeard();
// A node of its fleet heard (frames sealed with its key): what proves a fresh image on a node that
// only reports to the fleet and needs no home (the mesh sensor node, sensor-node/): its updates
// come from any board on its fleet, so hearing one is being reachable again.
void otaFleetHeard();
