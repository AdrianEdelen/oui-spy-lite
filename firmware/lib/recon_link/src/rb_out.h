/*
 * rb_out.h - the Recon's console output: every line goes to USB serial and,
 * while a phone is paired and subscribed, to the Bluetooth console
 * (rb_ble.h). Reads come from USB only; the BLE side's lines are read with
 * rb_ble_read() by the mesh console, which keeps one line buffer per source.
 *
 * The mesh layer's files include rb_out_redirect.h, which points Serial here,
 * so mesh.cpp / rid.cpp / rb_mesh.cpp reach both links unchanged. The modes
 * write through rb_serial (rb_hooks.h), which forwards here as well.
 */
#pragma once

#include <Arduino.h>

class RbOut : public Stream {
public:
    void begin(unsigned long baud) { ::Serial.begin(baud); }
    /* Never 0: with 0, HWCDC's no-progress countdown wraps and a write to a host that
     * isn't reading never returns (main.cpp). A mode asking for 0 (Flock-You) gets 1. */
    void setTxTimeoutMs(uint32_t ms) { ::Serial.setTxTimeoutMs(ms ? ms : 1); }
    int available() override { return ::Serial.available(); }
    int read() override { return ::Serial.read(); }
    int peek() override { return ::Serial.peek(); }
    void flush() override { ::Serial.flush(); }
    int availableForWrite() override { return ::Serial.availableForWrite(); }
    size_t write(uint8_t c) override { return write(&c, 1); }
    size_t write(const uint8_t *b, size_t n) override;
    using Print::write;
    /* Someone is listening: USB is open, or a paired phone subscribed. */
    operator bool() const;
    /* USB only (the host has the port open). */
    bool usb() const { return (bool)::Serial; }
};
extern RbOut rb_out;

/* An FPV link packet (A5 5A ...) for the app, written between console bytes
 * (the app splits packets out of the text by their length). USB: written if
 * the CDC buffer has room for all of it, else dropped. Returns true if sent. */
bool rb_out_usb_packet(const uint8_t *pkt, size_t n);

/* A line for USB alone. USB is the full feed for desktop tools (Kismet, Wireshark, the
 * dashboard); the Bluetooth console carries what the app uses, so a bulk dump the app
 * never reads goes here instead of crowding the phone's link. Dropped when USB has no
 * room for it. */
void rb_out_usb_line(const char *prefix, const char *text, size_t len);
/* MCP (rb_mcp.cpp): what a console verb prints, kept for the reply instead of sent. Only the
 * calling task's writes, between begin and end; past cap the rest is dropped. end returns the
 * bytes kept. */
void rb_out_capture_begin(char *buf, size_t cap);
size_t rb_out_capture_end(void);
/* MCP keeps what the verb running on this task prints (between begin and end): a verb that
 * would send its answer later, paced (rb_pace.h), prints it at once instead. */
bool rb_out_capturing(void);
/** Bytes the USB console takes now without waiting. */
size_t rb_out_usb_room(void);
/* Bulk output for a reader that asked for it (a screenshot): waits for room, up to ms in
 * all, so it arrives whole; a host that isn't reading costs at most ms. Bytes written. */
size_t rb_out_usb_wait(const uint8_t *b, size_t n, uint32_t ms);
