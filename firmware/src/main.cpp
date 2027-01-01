/**
 * main.cpp - OUI-SPY Recon Blue: the Recon display shell with Unified Blue.
 *
 * One source for every image in this folder: the unified image (all modes,
 * picked in the BLUE app) and the single-firmware images (one mode each).
 * The platformio.ini of each folder decides which modes are compiled in
 * (rb_config.h). Board bring-up is the display firmware's; then the shell
 * starts, then the mode, which runs as the shell's background service.
 */
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_heap_caps.h>

#include "shell.h"
#include "ouispy_exp.h"
#include "rb_crash.h"
#include "app_stick.h"
#include "car_mode.h"

void meshMacPrivacyBoot() __attribute__((weak));   /* mesh.cpp (an image with no mesh has none) */

void blue_begin(void);   /* app_blue.cpp */
void det_store_compact(void) __attribute__((weak));   /* mode_detector.cpp (an image with no Detector has none) */

void setup(void)
{
#if RB_APP_STICK
    /* Before all else: the USB port is the console's, whatever the last session did with it (app_stick.h). */
    if (app_stick_boot()) app_stick_run();
#endif
    car_mode_boot();

    /* First: why the last session ended (panic, watchdog, brownout, a USB host's reset),
     * before anything overwrites the record (rb_crash.cpp). */
    rb_crash_boot();

    /* A new random Wi-Fi address for this start, before any Wi-Fi comes up (mesh.cpp; Bluetooth
     * keeps its own, the phones' bonds stand on it). */
    if (meshMacPrivacyBoot) meshMacPrivacyBoot();

    /* The GPIO interrupt service (the touch controller's INT, shell_init's attachInterrupt) before
     * USB serial starts. The IDF installs it through the IPC task on this core, whose stack is
     * 1 KB, and an interrupt that lands in the middle of that puts its frame on that stack: a
     * power-up on 2026-11-28 overflowed it there (a stack watchpoint panic in ipc1, in setup). With
     * USB's interrupt not yet allocated, only the tick can land. attachInterrupt then finds the
     * service installed and only adds its handler. Same flags as the core's. */
    gpio_install_isr_service((int)ARDUINO_ISR_FLAG);

    /* Plain malloc goes to PSRAM above 32 bytes (the default was 4 KB): with
     * the default, every small allocation took internal RAM first, it sat at
     * about 9 KB free, and the Bluetooth controller failed its connection
     * allocations ("BLE_INIT: Malloc failed", the phone stuck connecting).
     * Wi-Fi, Bluetooth and DMA ask for internal RAM by capability, so they
     * keep it. Set after shell_init(): the link UART's driver buffers, the
     * LCD and touch keep their internal-RAM placement. */
    /* Room for the FPV passthrough (fpv stream 1) between console lines;
     * must be set before the first begin (the modes call begin again). */
    Serial.setTxBufferSize(32768);   /* two whole frames (about 12 KB each at the link's rate) */
    /* A firmware upload line (fwdata64) is up to ~5.5 KB when fast USB flash is enabled;
     * legacy fwdata lines are ~1 KB. */
#if OUISPY_EXP_FAST_USB_FLASH
    Serial.setRxBufferSize(8192);
#else
    Serial.setRxBufferSize(4096);
#endif
    Serial.begin(115200);
    /* Plugged into a computer that isn't reading the port, every write waited out
     * the TX timeout once the buffer filled, and the whole shell crawled: the
     * Bluetooth feed to the phone with it. A line that doesn't fit is dropped
     * for USB instead (rb_out.cpp).
     * 1 ms, not 0: in this core (HWCDC.cpp, Arduino-ESP32 2.0.17) a write that finds
     * the ring short of room counts its no-progress tries down from the timeout, and
     * from 0 the count wraps to 4294967295, so with a host that enumerates and never
     * reads (a car's head unit) the writing task waited about 49 days. With 1 it waits
     * 1 ms, marks the port not connected, keeps the newest bytes and returns; later
     * writes don't wait until the host reads again. rb_out.h holds every later call
     * to at least 1 ms. */
    Serial.setTxTimeoutMs(1);
    /* Room in NVS before Bluetooth (its bonds), the mesh (its key and counters) or a mode save
     * anything: the Detector's filter list took 4 entries a filter and a full NVS dropped the
     * fleet key at the next start (2026-12-07, a Seeed-built Recon at 126 free of 630). */
    if (det_store_compact) det_store_compact();
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);
    pinMode(PIN_BTN_A, INPUT_PULLUP);
    pinMode(PIN_BTN_B, INPUT_PULLUP);
    pinMode(PIN_LCD_BL, OUTPUT);
    digitalWrite(PIN_LCD_BL, LOW);

    shell_init();
    heap_caps_malloc_extmem_enable(32);
    blue_begin();
    shell_run();
}

void loop(void) {}
