#pragma once
/**
 * rb_crash.h - why the Recon restarted, kept across the reset and written to the SD card.
 *
 * Once a second the shell stamps a heartbeat into RTC memory, which survives a panic, a
 * watchdog and a brownout (not a power cut): uptime, the wall time, free memory, what the
 * shell loop was doing, the app on screen and the running mode, the USB and Bluetooth links,
 * and the last console output. A panic or a watchdog also leaves an ELF core dump in the
 * coredump partition. After an unexpected reset the next boot appends all of it to
 * /sd/crash/crash.log in plain text, with the raw core dump beside it (core-<boot>.bin), and
 * keeps a summary in NVS for the console:
 *   crash              the last unexpected reset, and how many since `crash clear`
 *   crash clear        forget them (the log on the card stays)
 *   crash test panic   crash on purpose (abort), to check the recorder
 *   crash test wdt     hold CPU 0 until the task watchdog fires
 *   crash files        CRASHFILE {"name":"crash/<file>","size"} per file in /sd/crash, then
 *                      OK crash files <n>; `capget crash/<file> [offset] [length]` sends one,
 *                      on USB alone (CAPGET, CAPD, CAPEND as mode_ctl.cpp sends any file)
 * Decode a backtrace with the firmware.elf of that build (its RB_BUILD stamp is in the log):
 *   xtensa-esp32s3-elf-addr2line -pfiaC -e firmware.elf <addresses>
 *   espcoredump.py info_corefile --core-format raw -c core-<boot>.bin firmware.elf
 */
#include <Arduino.h>

void rb_crash_boot(void);                              /* first thing in setup() */
void rb_crash_phase(const char *what);                 /* a string literal: what the loop does now */
void rb_crash_beat(const char *app, const char *mode); /* once a second, from the shell loop */
void rb_crash_tail(const uint8_t *b, size_t n);        /* the console's output (rb_out.cpp) */
void rb_crash_service(void);                           /* shell loop: writes a pending reset to the card */
const char *rb_crash_last(void);                       /* this boot followed an unexpected reset: why */
bool rb_crash_console(const String &verb, const String &rest);
