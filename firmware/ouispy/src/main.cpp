/**
 * main.cpp - OUI-SPY: the Recon's unified firmware on the bare OUI SPY board (a XIAO ESP32-S3:
 * no screen, no C5). See ../platformio.ini.
 *
 * Bring-up is the Recon's (src/main.cpp) without the display: the crash record first, the USB
 * console's buffers, then the modes, the phone's Bluetooth console and the mesh (hl_begin), and
 * the shell's loop with no screen (hl_run: the buzzer, the crash heartbeat and the background
 * service every pass). lib/recon_shell/src/hl_shell.cpp has both.
 */
#include <Arduino.h>
#include <esp_heap_caps.h>

#include "ouispy_exp.h"
#include "rb_crash.h"

void meshMacPrivacyBoot() __attribute__((weak));   /* mesh.cpp (an image with no mesh has none) */

void hl_begin(void);
void hl_run(void);

void setup(void)
{
    /* First: why the last session ended (panic, watchdog, brownout, a USB host's reset),
     * before anything overwrites the record (rb_crash.cpp). */
    rb_crash_boot();

    /* A new random Wi-Fi address for this start, before any Wi-Fi comes up (mesh.cpp; Bluetooth
     * keeps its own, the phones' bonds stand on it). */
    if (meshMacPrivacyBoot) meshMacPrivacyBoot();

    /* As the Recon (src/main.cpp): fwdata64 lines are up to ~5.5 KB when fast USB flash is
     * enabled; legacy fwdata lines are ~1 KB. */
    Serial.setTxBufferSize(8192);
#if OUISPY_EXP_FAST_USB_FLASH
    Serial.setRxBufferSize(8192);
#else
    Serial.setRxBufferSize(4096);
#endif
    Serial.begin(115200);
    Serial.setTxTimeoutMs(1);

    /* Plain malloc to PSRAM above 32 bytes, as on the Recon: internal RAM is the radios'
     * (Bluetooth's connection buffers, Wi-Fi, DMA ask for it by capability). */
    heap_caps_malloc_extmem_enable(32);
    hl_begin();
    hl_run();
}

void loop(void) {}
