// c5_boot_s3.cpp - the display's side of c5_boot_test.cpp: lib/oui_mesh/src/c5_ota.cpp as the S3 runs
// it (test/host/stubs for Arduino), its link and its clock the test's. Built apart from the test (whose
// ESP-IDF stand-ins are the C5's), with c5_ota.cpp, and linked to it (run_tests.sh).
#include <Arduino.h>
#include "c5_ota.h"
#include "rb_out.h"
#include "shell.h"

// the test's side (c5_boot_test.cpp)
uint32_t c5b_s3_ms(void);
void c5b_s3_send(uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len);
void c5b_s3_line(const char *s, size_t n);

uint32_t millis() { return c5b_s3_ms(); }
uint32_t micros() { return c5b_s3_ms() * 1000u; }
void shell_link_send(uint8_t type, uint8_t a, uint8_t b, const uint8_t *payload, int len)
{
    c5b_s3_send(type, a, b, payload, len);
}
void shell_link_hold_rate(uint32_t ms) { (void)ms; }

HostSerial Serial;
int HostSerial::availableForWrite() { return 65536; }
size_t HostSerial::write(const uint8_t *, size_t n) { return n; }
HostSerial::operator bool() const { return false; }

RbOut rb_out;                                    // c5_ota.cpp's Serial (rb_out_redirect.h): its lines to the test
size_t RbOut::write(const uint8_t *b, size_t n)
{
    c5b_s3_line((const char *)b, n);
    return n;
}
RbOut::operator bool() const { return true; }

// what the test calls
void c5b_s3_tick(void) { c5OtaTick(); }
void c5b_s3_boot(int slot) { c5OtaBootAuto((uint8_t)slot); }
void c5b_s3_answer(uint8_t a, uint8_t b, const uint8_t *p, int len) { shell_link_ota_ack(a, b, p, len); }
int c5b_s3_pending(void) { return c5OtaBootPending(); }
int c5b_s3_done_slot(void) { return c5OtaBootDoneSlot(); }
uint32_t c5b_s3_done_age(void) { return c5OtaBootDoneAge(); }
const char *c5b_s3_error(void) { return c5OtaBootError(); }

// An update through c5OtaStart, as the console's fwbegin/fwend hand one over: false with its refusal.
#include "link_ota.h"
bool c5b_s3_update(const uint8_t *img, uint32_t size, char *err, size_t n)
{
    uint8_t sha[32];
    link_sha256_t c;
    link_sha256_init(&c);
    link_sha256_update(&c, img, size);
    link_sha256_finish(&c, sha);
    uint8_t *buf = (uint8_t *)malloc(size);
    memcpy(buf, img, size);
    String e;
    bool ok = c5OtaStart(buf, size, sha, e);
    snprintf(err, n, "%s", e.c_str());
    return ok;
}
int c5b_s3_phase(void)
{
    uint32_t done, size;
    const char *err;
    return c5OtaPhase(&done, &size, &err);
}
