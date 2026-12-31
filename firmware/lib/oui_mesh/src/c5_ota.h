#pragma once
// Firmware updates for the Recon board's C5, relayed by the display over the
// board's UART link (c5_ota.cpp; protocol in recon_shell/src/link_ota.h).
//
// A C5 image reaches the S3 like an S3 image does: staged on the console
// (fwbegin / fwdata / fwend over USB, or from the phone app over Bluetooth),
// or sent by the home over the mesh (fwsend). mesh_ota.cpp tells them apart
// by the chip id in the image header and hands C5 images here instead of
// installing them. The S3 then sends the image to the C5 a 4 KB block at a
// time; the C5 writes it to its spare OTA slot, checks it and restarts into
// it, and confirms it once the S3 queries it (the S3 queries every few
// seconds), or rolls back.
//
// Console output: C5OTA {...} progress lines while an update runs (as the
// mesh's OTA lines), and C5 {...} for the `c5` verb.
#include <Arduino.h>

// Takes ownership of img (a heap / PSRAM buffer; freed when done, or now on
// failure). False, with err, when the image is not for the C5 or one is
// already running.
bool c5OtaStart(uint8_t* img, uint32_t size, const uint8_t sha[32], String& err);
// Whether c5OtaStart would take this image now, asked without handing it over: false, with
// err, for the refusals c5OtaStart makes (not a C5 image, an update running, no slot for it).
bool c5OtaWouldTake(const uint8_t* img, uint32_t size, String& err);
bool c5OtaBusy();
void c5OtaAbort();
// The update going on, or the last one, for a screen (the SDR tile's install): 0 idle,
// 1 erasing, 2 sending, 3 verifying, 4 done, 5 failed; bytes the C5 has of size; the error
// text after a failure.
uint8_t c5OtaPhase(uint32_t* done, uint32_t* size, const char** err);
// Boot the image already in a C5 slot (0, 1 or 2); the answer comes as a line.
void c5OtaBoot(uint8_t slot);
// The C5 co-scan's and the SDR's own slot switches (not counted as a hand-picked slot), and
// how long ago a slot was picked by hand (c5boot): the co-scan leaves the C5
// alone for 2 minutes after, so an update can be aimed at the other slot.
//
// A switch is asked for again every 600 ms until the C5 answers it (8 tries): one lost
// packet must not leave the C5 in the image it was in. The C5 answers, then restarts into
// the slot 300 ms later (or answers at once when it runs it already). From its answer until
// the new image has answered a query, c5OtaStatus has nothing: the last status said what the
// C5 ran before, and it is asked again every 700 ms meanwhile.
void c5OtaBootAuto(uint8_t slot);
uint32_t c5OtaManualBootAge();
// A switch on its way: the slot asked for, -1 none. Cancel: stop asking (the link is
// handed to ESP-SDR, which does not speak this protocol).
int c5OtaBootPending();
void c5OtaBootCancel();
// The last switch the C5 confirmed: its slot (-1 none), ms since (UINT32_MAX never).
int c5OtaBootDoneSlot();
uint32_t c5OtaBootDoneAge();
// Why the last switch went wrong: "" none (cleared by the next one), else the C5 refused the
// slot ("refused ...") or never answered ("no answer ...").
const char* c5OtaBootError();
// Ask the C5 what it runs, print C5 {...}.
void c5OtaPrintStatus();
// Is this image for the C5 (chip id in its header)?
bool c5OtaIsC5Image(const uint8_t* hdr, uint32_t len);

// The C5's last STATUS text ({"run":..,"s0":{"kind":..},"s1":{..}}, and "s2"
// merged in from its second packet on a C5 with three slots, with "sha", each
// slot's build: link_ota.h link_ota_slot_shas) and its age in ms; false while
// nothing has been heard. Ask again now with c5OtaQuery() (the answer arrives
// in a few ms over the link). Room for both packets whole: 2 x 255.
#define C5_STATUS_MAX 512
bool c5OtaStatus(char* out, size_t n, uint32_t* ageMs);
void c5OtaQuery();

void c5OtaTick();
