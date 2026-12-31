#include "rb_out.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "rb_ble.h"
#include <string.h>

RbOut rb_out;

static char *s_cap;                      /* rb_out_capture_begin: where a verb's print goes */
static size_t s_capN, s_capMax;
static TaskHandle_t s_capTask;

void rb_out_capture_begin(char *buf, size_t cap)
{
    s_capN = 0;
    s_capMax = cap;
    s_capTask = xTaskGetCurrentTaskHandle();
    s_cap = buf;
}

size_t rb_out_capture_end(void)
{
    s_cap = nullptr;
    return s_capN;
}

bool rb_out_capturing(void) { return s_cap && s_capTask == xTaskGetCurrentTaskHandle(); }

void rb_crash_tail(const uint8_t *b, size_t n) __attribute__((weak));   /* rb_crash.cpp */

/* One USB writer at a time: the room check and the write are one step. Done apart,
 * two tasks could both see room for their line, and the second write found it gone;
 * HWCDC then waits for the host to read (1 ms at most now, main.cpp, and the rest of
 * that line is lost; with the old timeout of 0, forever). The hold is a copy into the
 * CDC ring, microseconds. A writer that can't have it within 200 us leaves its line
 * off USB, as when the ring is full: Bluetooth gets it either way, so USB still never
 * holds up the phone. Not a FreeRTOS mutex: a stopping mode's task can be deleted
 * mid-write (mode_manager.cpp), and a mutex it held would stay taken; a hold older
 * than 100 ms is taken over instead. Only these functions write to USB through it;
 * code that prints to ::Serial directly doesn't take it (rb_ble.cpp, rb_scan.cpp,
 * shell.cpp, a few boot lines), so a collision with that can still cost one line's
 * tail, bounded by the 1 ms timeout. */
static portMUX_TYPE s_usbMux = portMUX_INITIALIZER_UNLOCKED;
static bool s_usbBusy;
static uint32_t s_usbAt;

static bool usbTake(void)
{
    uint32_t t0 = micros();
    for (;;) {
        uint32_t now = millis();
        bool got = false;
        portENTER_CRITICAL(&s_usbMux);
        if (!s_usbBusy || now - s_usbAt > 100) {
            s_usbBusy = true;
            s_usbAt = now;
            got = true;
        }
        portEXIT_CRITICAL(&s_usbMux);
        if (got) return true;
        if (micros() - t0 > 200) return false;
    }
}

static void usbGive(void)
{
    portENTER_CRITICAL(&s_usbMux);
    s_usbBusy = false;
    portEXIT_CRITICAL(&s_usbMux);
}

size_t RbOut::write(const uint8_t *b, size_t n)
{
    if (s_cap && s_capTask == xTaskGetCurrentTaskHandle()) {   /* MCP is running a verb */
        size_t k = s_capMax - s_capN < n ? s_capMax - s_capN : n;
        memcpy(s_cap + s_capN, b, k);
        s_capN += k;
        return n;
    }
    /* USB never holds up the phone: whole, or not at all when the host isn't
     * reading (its buffer full), and Bluetooth gets it either way. */
    if (usbTake()) {
        if ((bool)::Serial && ::Serial.availableForWrite() >= (int)n) ::Serial.write(b, n);
        usbGive();
    }
    rb_ble_text(b, n);
    if (rb_crash_tail) rb_crash_tail(b, n);   /* the last console output, kept for a crash log */
    return n;
}

RbOut::operator bool() const { return (bool)::Serial || rb_ble_ready(); }

size_t rb_out_usb_room(void)
{
    if (!(bool)::Serial) return 0;
    int r = ::Serial.availableForWrite();
    return r > 0 ? (size_t)r : 0;
}

size_t rb_out_usb_wait(const uint8_t *b, size_t n, uint32_t ms)
{
    size_t done = 0;
    uint32_t t0 = millis();
    while (done < n && (bool)::Serial) {
        size_t k = 0;
        if (usbTake()) {
            int room = ::Serial.availableForWrite();
            if (room > 0) {
                k = (size_t)room < n - done ? (size_t)room : n - done;
                k = ::Serial.write(b + done, k);
            }
            usbGive();
        }
        if (k) {
            done += k;
        } else if (millis() - t0 > ms) {
            break;
        } else {
            delay(1);
        }
    }
    return done;
}

bool rb_out_usb_packet(const uint8_t *pkt, size_t n)
{
    if (!usbTake()) return false;
    bool ok = (bool)::Serial && ::Serial.availableForWrite() >= (int)n && ::Serial.write(pkt, n) == n;
    usbGive();
    return ok;
}

void rb_out_usb_line(const char *prefix, const char *text, size_t len)
{
    size_t pn = strlen(prefix);
    if (!usbTake()) return;
    if ((bool)::Serial && ::Serial.availableForWrite() >= (int)(pn + len + 1)) {
        if (pn) ::Serial.write((const uint8_t *)prefix, pn);
        ::Serial.write((const uint8_t *)text, len);
        ::Serial.write('\n');
    }
    usbGive();
}
