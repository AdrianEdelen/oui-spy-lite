/**
 * rb_crash.cpp - why the Recon restarted, kept across the reset and written to the SD card.
 * See rb_crash.h. Console replies go through rb_out (USB and the phone); `Serial` here is the
 * USB port itself, read for whether a host is attached and reading.
 */
#include "rb_crash.h"
#include "loop_prof.h"

#include <Preferences.h>
#include <dirent.h>
#include <esp_attr.h>
#include <esp_core_dump.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "rb_ble.h"
#include "rb_build_stamp.h"
#include "rb_out.h"
#include "rb_scan.h"
#include "shell.h"

bool map_sd_ready(void);                  /* map_tiles.cpp: mounts the card if it is not yet */

#define CR_MAGIC 0x52435234u              /* "RCR4" */
#define TAIL_N 1024                       /* the console's last output (a power of two) */
#define LOG_DIR "/sd/crash"
#define LOG_PATH LOG_DIR "/crash.log"
#define LOG_OLD LOG_DIR "/crash-old.log"
#define LOG_MAX (512 * 1024)              /* then crash.log moves to crash-old.log */
#define NVS_NS "crash"

enum : uint32_t { F_USB = 1, F_USB_FULL = 2, F_BLE = 4 };

typedef struct {
    uint32_t magic, check;
    uint32_t boot;                        /* boots since this record began */
    uint32_t build;                       /* the firmware that wrote it (a hash of RB_BUILD) */
    uint32_t up_s;                        /* uptime at the last heartbeat */
    uint32_t epoch;                       /* the wall time then (0: no clock yet) */
    uint32_t heap, heap_min, heap_big, psram;
    uint32_t flags;
    uint32_t scan_res;                    /* devices NimBLE's scan held (rb_scan_results) */
    uint32_t af_n;                        /* allocations that failed in this run (allocFailed) */
    uint32_t af_size, af_caps, af_up_s;   /* the last one: its size, its caps, when */
    char af_task[16];                     /* the task that asked for it */
    const char *phase, *app, *mode;       /* string literals (flash), checked before use */
    uint32_t tail_n;                      /* bytes ever written to the tail */
    char tail[TAIL_N];
} rec_t;

static RTC_NOINIT_ATTR rec_t s_rtc;       /* survives panics, watchdogs and brownouts */
/* Internal RAM is what Bluetooth runs short of (its controller cannot map a buffer page,
 * asserts and spins until the task watchdog fires): everything here that is not the RTC
 * record lives in PSRAM, and only after an unexpected reset. */
static rec_t *s_prevp;                    /* the session before this boot, copied out at boot */
#define s_prev (*s_prevp)
static bool s_had;                        /* s_prev is a real heartbeat of this firmware */
static bool s_pending;                    /* a reset or a core dump waits for the card */
static esp_reset_reason_t s_why;
static uint32_t s_chip;                   /* the chip's own reset code */
static bool s_core;                       /* a core dump waits in flash */
static esp_core_dump_summary_t *s_sump; /* its summary */
#define s_sum (*s_sump)
static char s_last[40];                   /* "TASK WATCHDOG": this boot followed an unexpected reset */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* ------------------------------------------------------------------ names */
static uint32_t buildHash(void)
{
    uint32_t h = 2166136261u;
    for (const char *p = RB_BUILD; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
    return h;
}

static const char *reasonName(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON: return "POWER-ON";
        case ESP_RST_EXT: return "EXTERNAL PIN";
        case ESP_RST_SW: return "SOFTWARE RESTART";
        case ESP_RST_PANIC: return "PANIC";
        case ESP_RST_INT_WDT: return "INTERRUPT WATCHDOG";
        case ESP_RST_TASK_WDT: return "TASK WATCHDOG";
        case ESP_RST_WDT: return "WATCHDOG";
        case ESP_RST_DEEPSLEEP: return "DEEP SLEEP";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        case ESP_RST_SDIO: return "SDIO";
        default: return "UNKNOWN";
    }
}

static const char *chipName(uint32_t c)
{
    switch (c) {
        case 0x01: return "power-on or chip brownout";
        case 0x03: return "software (system)";
        case 0x05: return "deep sleep";
        case 0x07: return "main watchdog 0";
        case 0x08: return "main watchdog 1";
        case 0x09: return "RTC watchdog";
        case 0x0B: return "main watchdog 0 (CPU)";
        case 0x0C: return "software (CPU): a panic or esp_restart";
        case 0x0D: return "RTC watchdog (CPU)";
        case 0x0F: return "brownout: the supply dipped";
        case 0x10: return "RTC watchdog (system)";
        case 0x11: return "main watchdog 1 (CPU)";
        case 0x12: return "super watchdog";
        case 0x13: return "clock glitch";
        case 0x14: return "eFuse CRC";
        case 0x15: return "the USB host reset the chip (serial lines)";
        case 0x16: return "the USB host reset the chip (JTAG)";
        case 0x17: return "power glitch";
        default: return "?";
    }
}

/* A string literal from the record: only from flash, only printable, never past n - 1. */
static const char *lit(const char *p, char *out, size_t n)
{
    uintptr_t a = (uintptr_t)p;
    size_t k = 0;
    if (a >= 0x3C000000u && a < 0x3E000000u)
        for (; k + 1 < n && p[k] >= 32 && p[k] < 127; k++) out[k] = p[k];
    if (!k) { out[0] = '-'; k = 1; }
    out[k] = 0;
    return out;
}

static const char *hms(uint32_t s, char *out, size_t n)
{
    snprintf(out, n, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    return out;
}

static const char *when(uint32_t epoch, char *out, size_t n)
{
    if (!epoch) return strncpy(out, "no clock yet", n);
    time_t t = (time_t)epoch;
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, n, "%Y-%m-%d %H:%M:%S UTC", &tm);
    return out;
}

/* Every allocation that fails, counted, and the last one kept with the task that asked for it:
 * the crash log then says who went short (the Bluetooth controller, when internal RAM ran out).
 * In IRAM, plain stores and IRAM calls only: it runs wherever the allocator was called. */
static void IRAM_ATTR allocFailed(size_t size, uint32_t caps, const char *fn)
{
    (void)fn;
    if (s_rtc.magic != CR_MAGIC) return;
    s_rtc.af_n++;
    s_rtc.af_size = (uint32_t)size;
    s_rtc.af_caps = caps;
    s_rtc.af_up_s = (uint32_t)(xTaskGetTickCount() / configTICK_RATE_HZ);
    const char *n = pcTaskGetName(nullptr);
    size_t i = 0;
    if (n)
        for (; i + 1 < sizeof s_rtc.af_task && n[i]; i++) s_rtc.af_task[i] = n[i];
    s_rtc.af_task[i] = 0;
}

static const char *capsName(uint32_t c, char *out, size_t n)
{
    snprintf(out, n, "%s%s%s%s%s", c & MALLOC_CAP_INTERNAL ? " internal" : "", c & MALLOC_CAP_DMA ? " DMA" : "",
             c & MALLOC_CAP_SPIRAM ? " PSRAM" : "", c & MALLOC_CAP_32BIT ? " 32-bit" : "", c & MALLOC_CAP_EXEC ? " exec" : "");
    if (!out[0]) snprintf(out, n, " any");
    return out + 1;
}

/* ------------------------------------------------------------------- boot */
static void remember(void)
{
    char ph[24], app[24], mode[24];
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putUInt("n", p.getUInt("n", 0) + 1);
    if (!p.getUInt("since", 0) && s_had && s_prev.epoch) p.putUInt("since", s_prev.epoch);
    p.putUChar("rsn", (uint8_t)s_why);
    p.putUChar("chip", (uint8_t)s_chip);
    p.putUInt("up", s_had ? s_prev.up_s : 0);
    p.putUInt("at", s_had ? s_prev.epoch : 0);
    p.putString("ph", s_had ? lit(s_prev.phase, ph, sizeof ph) : "-");
    p.putString("app", s_had ? lit(s_prev.app, app, sizeof app) : "-");
    p.putString("mode", s_had ? lit(s_prev.mode, mode, sizeof mode) : "-");
    p.putString("task", s_core ? s_sum.exc_task : "");
    p.putUInt("pc", s_core ? s_sum.exc_pc : 0);
    p.end();
}

void rb_crash_boot(void)
{
    s_why = esp_reset_reason();
    s_chip = (uint32_t)esp_rom_get_reset_reason(0);
    uint32_t build = buildHash();
    bool valid = s_rtc.magic == CR_MAGIC && s_rtc.check == (CR_MAGIC ^ s_rtc.boot ^ s_rtc.build) &&
                 s_rtc.tail_n < 0x40000000u;
    bool same = valid && s_rtc.build == build;          /* not a new firmware since the heartbeat */
    bool usb = s_chip == 0x15 || s_chip == 0x16;
    bool bad;
    switch (s_why) {
        case ESP_RST_PANIC:
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:
        case ESP_RST_BROWNOUT: bad = true; break;
        /* A power-on whose heartbeat survived in RTC memory: the supply dipped (a car's USB
         * port, a loose cable, no battery to ride it out), it was not cut. A whole-chip
         * brownout reads as a power-on too. A real power cut loses the record: not logged. */
        case ESP_RST_POWERON: bad = same && s_rtc.up_s > 0; break;
        /* a flash resets the chip over USB too: only a reset into the same firmware counts */
        default: bad = usb && same; break;
    }
    if (esp_core_dump_image_check() == ESP_OK) {
        s_sump = (esp_core_dump_summary_t *)heap_caps_calloc(1, sizeof *s_sump, MALLOC_CAP_SPIRAM);
        s_core = s_sump && esp_core_dump_get_summary(s_sump) == ESP_OK;
    }
    if (bad && !(s_prevp = (rec_t *)heap_caps_malloc(sizeof(rec_t), MALLOC_CAP_SPIRAM))) bad = false;
    if (bad) {
        memcpy(&s_prev, &s_rtc, sizeof s_prev);
        s_had = same;
        snprintf(s_last, sizeof s_last, "%s",
                 s_why == ESP_RST_POWERON ? "POWER DIP"
                 : usb && !(s_why == ESP_RST_PANIC || s_why == ESP_RST_TASK_WDT || s_why == ESP_RST_INT_WDT || s_why == ESP_RST_WDT)
                     ? "USB HOST RESET"
                     : reasonName(s_why));
        remember();
    }
    s_pending = bad || s_core;

    /* this boot's record */
    uint32_t boot = valid ? s_rtc.boot + 1 : 1;
    memset(&s_rtc, 0, sizeof s_rtc);
    s_rtc.boot = boot;
    s_rtc.build = build;
    s_rtc.phase = "setup";
    s_rtc.magic = CR_MAGIC;
    s_rtc.check = CR_MAGIC ^ boot ^ build;
    heap_caps_register_failed_alloc_callback(allocFailed);
}

const char *rb_crash_last(void) { return s_last[0] ? s_last : nullptr; }

/* -------------------------------------------------------------- heartbeat */
void rb_crash_phase(const char *what)
{
    s_rtc.phase = what;
#ifndef BOARD_OUISPY_XIAO
    loop_prof_mark(what);   /* the screen loop's profile (loop_prof.h): the step's time from here to the next mark */
#endif
}

void rb_crash_beat(const char *app, const char *mode)
{
    uint32_t f = 0;
    if ((bool)Serial) {
        f |= F_USB;
        if (Serial.availableForWrite() < 512) f |= F_USB_FULL;   /* attached, not reading */
    }
    if (!strcmp(rb_ble_state(), "connected")) f |= F_BLE;
    time_t t = time(nullptr);
    s_rtc.up_s = millis() / 1000;
    s_rtc.epoch = t > 1600000000 ? (uint32_t)t : 0;
    s_rtc.heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_rtc.heap_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    s_rtc.heap_big = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    s_rtc.psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_rtc.flags = f;
    s_rtc.scan_res = rb_scan_results();
    s_rtc.app = app;
    s_rtc.mode = mode;
}

void rb_crash_tail(const uint8_t *b, size_t n)
{
    /* console text only: binary streams (FPV frames, file transfers) are skipped */
    if (!n || n > 512 || s_rtc.magic != CR_MAGIC) return;
    if (b[0] < 9 || (b[0] > 13 && b[0] < 32)) return;
    /* nor a chat line (CHAT, CHATPIC, CHATINFO, ...): a message's text never reaches the card's
     * crash log (chat.cpp prints each line in one write) */
    if (n >= 4 && memcmp(b, "CHAT", 4) == 0) return;
    portENTER_CRITICAL(&s_mux);
    uint32_t w = s_rtc.tail_n;
    for (size_t i = 0; i < n; i++) s_rtc.tail[(w + i) & (TAIL_N - 1)] = (char)b[i];
    s_rtc.tail_n = w + (uint32_t)n;
    portEXIT_CRITICAL(&s_mux);
}

/* ------------------------------------------------------------------- card */
static void writeTail(FILE *f, const rec_t &r)
{
    uint32_t n = r.tail_n < TAIL_N ? r.tail_n : TAIL_N;
    uint32_t start = r.tail_n < TAIL_N ? 0 : r.tail_n & (TAIL_N - 1);
    bool lineStart = true;
    bool skip = r.tail_n > TAIL_N;            /* the first line is cut: start at the next */
    for (uint32_t i = 0; i < n; i++) {
        char c = r.tail[(start + i) & (TAIL_N - 1)];
        if (skip) {
            if (c == '\n') skip = false;
            continue;
        }
        if (c == '\r') continue;
        if (lineStart) fputs("  | ", f);
        lineStart = c == '\n';
        fputc(c == '\n' || (c >= 32 && c < 127) || c == '\t' ? c : '.', f);
    }
    if (!lineStart) fputc('\n', f);
}

static bool writeLog(void)
{
    mkdir(LOG_DIR, 0777);
    struct stat st;
    if (stat(LOG_PATH, &st) == 0 && st.st_size > LOG_MAX) {
        remove(LOG_OLD);
        rename(LOG_PATH, LOG_OLD);
    }
    FILE *f = fopen(LOG_PATH, "a");
    if (!f) return false;
    char a[40], b[40], c[40];
    fprintf(f, "\n==== UNEXPECTED RESET before boot %lu ====\n", (unsigned long)s_rtc.boot);
    fprintf(f, "reason          %s (esp %d; chip 0x%02lX: %s)\n", s_last[0] ? s_last : reasonName(s_why), (int)s_why,
            (unsigned long)s_chip, chipName(s_chip));
    if (s_had) {
        fprintf(f, "last heartbeat  %s, after running %s\n", when(s_prev.epoch, a, sizeof a), hms(s_prev.up_s, b, sizeof b));
        fprintf(f, "doing           %s\n", lit(s_prev.phase, a, sizeof a));
        fprintf(f, "screen, mode    %s, %s\n", lit(s_prev.app, b, sizeof b), lit(s_prev.mode, c, sizeof c));
        fprintf(f, "links           USB %s%s; Bluetooth %s\n", s_prev.flags & F_USB ? "host attached" : "no host",
                s_prev.flags & F_USB_FULL ? " (not reading: its buffer full)" : "",
                s_prev.flags & F_BLE ? "connected" : "not connected");
        fprintf(f, "memory          internal %lu free, %lu lowest, %lu largest block; PSRAM %lu KB free\n",
                (unsigned long)s_prev.heap, (unsigned long)s_prev.heap_min, (unsigned long)s_prev.heap_big,
                (unsigned long)(s_prev.psram / 1024));
        fprintf(f, "scan results    %lu devices held by NimBLE's scan\n", (unsigned long)s_prev.scan_res);
        if (s_prev.af_n) {
            char t[sizeof s_prev.af_task + 1];
            memcpy(t, s_prev.af_task, sizeof s_prev.af_task);
            t[sizeof s_prev.af_task] = 0;
            for (char *q = t; *q; ++q)
                if (*q < 32 || *q > 126) *q = '?';
            fprintf(f, "failed allocs   %lu in that run; the last %lu bytes (%s) for %s, after running %s\n",
                    (unsigned long)s_prev.af_n, (unsigned long)s_prev.af_size, capsName(s_prev.af_caps, a, sizeof a),
                    t[0] ? t : "-", hms(s_prev.af_up_s, b, sizeof b));
        } else {
            fprintf(f, "failed allocs   none in that run\n");
        }
    } else if (s_why != ESP_RST_POWERON) {
        fprintf(f, "(no heartbeat from before it: a new firmware, or the first boot after a power cut)\n");
    }
    fprintf(f, "firmware        %s (decode with that build's firmware.elf)\n", RB_BUILD);
    if (s_core) {
        fprintf(f, "crashed task    %s, pc 0x%08lX\n", s_sum.exc_task, (unsigned long)s_sum.exc_pc);
        fprintf(f, "backtrace      ");
        for (uint32_t i = 0; i < s_sum.exc_bt_info.depth && i < 16; i++) fprintf(f, " 0x%08lX", (unsigned long)s_sum.exc_bt_info.bt[i]);
        fprintf(f, "%s\n", s_sum.exc_bt_info.corrupted ? " (corrupted)" : "");
        fprintf(f, "core dump       " LOG_DIR "/core-%lu.bin\n", (unsigned long)s_rtc.boot);
    }
    if (s_had && s_prevp && s_prev.tail_n) {
        fprintf(f, "console before it:\n");
        writeTail(f, s_prev);
    }
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

static bool copyCore(void)
{
    size_t addr = 0, size = 0;
    if (esp_core_dump_image_get(&addr, &size) != ESP_OK || !size) return true;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
    if (!p || addr < p->address || addr + size > p->address + p->size) return true;
    const void *src = nullptr;
    spi_flash_mmap_handle_t h;
    if (esp_partition_mmap(p, addr - p->address, size, SPI_FLASH_MMAP_DATA, &src, &h) != ESP_OK) return true;
    char path[48];
    snprintf(path, sizeof path, LOG_DIR "/core-%lu.bin", (unsigned long)s_rtc.boot);
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(src, 1, size, f) == size;       /* mapped flash: no internal-RAM buffer */
    if (f) fclose(f);
    spi_flash_munmap(h);
    return ok;
}

void rb_crash_service(void)
{
    static uint32_t tryAt;
    if (!s_pending) return;
    uint32_t now = millis();
    if (now < 8000 || (tryAt && now - tryAt < 60000)) return;   /* once the boot settles; then once a minute */
    tryAt = now;
    if (!map_sd_ready()) return;                                /* no card: the summary stays in NVS */
    shell_spi_lock();
    bool ok = writeLog();
    if (ok && s_core) ok = copyCore();
    shell_spi_unlock();
    if (!ok) return;
    s_pending = false;
    if (s_core) {
        esp_core_dump_image_erase();                            /* copied: the next crash gets the room */
        s_core = false;
    }
    rb_out.printf("[CRASH] the last unexpected reset is on the card: " LOG_PATH "\n");
}

/* ---------------------------------------------------------------- console */
static void hog(void *)
{
    for (;;) __asm__ __volatile__("nop");   /* never yields: CPU 0's idle task starves */
}

bool rb_crash_console(const String &verb, const String &rest)
{
    if (verb != "crash") return false;
    String r = rest;
    r.trim();
    r.toLowerCase();
    if (r == "clear") {
        Preferences p;
        if (p.begin(NVS_NS, false)) {
            p.clear();
            time_t t = time(nullptr);
            if (t > 1600000000) p.putUInt("since", (uint32_t)t);
            p.end();
        }
        rb_out.println("OK crash: cleared (the log on the card stays)");
        return true;
    }
    if (r == "test panic") {
        rb_out.println("OK crash: abort() now, on purpose");
        delay(200);
        abort();
    }
    if (r == "test wdt") {
        rb_out.println("OK crash: holding CPU 0; the task watchdog fires in about 5 s");
        delay(200);
        xTaskCreatePinnedToCore(hog, "crashtest", 2048, nullptr, configMAX_PRIORITIES - 1, nullptr, 0);
        return true;
    }
    if (r == "files") {                   /* the folder on the card; capget crash/<file> sends one (USB) */
        if (!map_sd_ready()) {
            rb_out.println("ERR crash files: no card");
            return true;
        }
        int n = 0;
        shell_spi_lock();
        DIR *d = opendir(LOG_DIR);
        shell_spi_unlock();
        while (d) {
            char line[120] = "";
            shell_spi_lock();
            struct dirent *e = readdir(d);
            if (e && e->d_type != DT_DIR && e->d_name[0] != '.') {
                char p[80];
                struct stat st;
                snprintf(p, sizeof p, LOG_DIR "/%s", e->d_name);
                if (!stat(p, &st))
                    snprintf(line, sizeof line, "CRASHFILE {\"name\":\"crash/%s\",\"size\":%lu}\n", e->d_name,
                             (unsigned long)st.st_size);
            }
            if (!e) closedir(d);
            shell_spi_unlock();
            if (!e) break;
            if (line[0]) {
                rb_out.print(line);         /* the console can wait; the panel must not */
                n++;
            }
        }
        rb_out.printf("OK crash files %d\n", n);
        return true;
    }
    if (r.length()) {
        rb_out.println("ERR usage: crash [clear | files | test panic | test wdt]");
        return true;
    }
    Preferences p;
    if (!p.begin(NVS_NS, true)) {
        rb_out.println("OK crash: no unexpected reset recorded");
        return true;
    }
    uint32_t n = p.getUInt("n", 0);
    char a[40], b[40], c[24];
    if (!n) {
        rb_out.printf("OK crash: no unexpected reset since %s\n", p.getUInt("since", 0) ? when(p.getUInt("since", 0), a, sizeof a) : "the record began");
    } else {
        String task = p.getString("task", "");
        rb_out.printf("OK crash: %lu unexpected reset%s since %s; the last: %s (chip 0x%02X) at %s after %s, doing %s, "
                      "screen %s, mode %s%s%s%s; log: " LOG_PATH "%s\n",
                      (unsigned long)n, n == 1 ? "" : "s",
                      p.getUInt("since", 0) ? when(p.getUInt("since", 0), a, sizeof a) : "the record began",
                      reasonName((esp_reset_reason_t)p.getUChar("rsn", 0)), p.getUChar("chip", 0),
                      when(p.getUInt("at", 0), b, sizeof b), hms(p.getUInt("up", 0), c, sizeof c),
                      p.getString("ph", "-").c_str(), p.getString("app", "-").c_str(), p.getString("mode", "-").c_str(),
                      task.length() ? ", task " : "", task.c_str(),
                      p.getUInt("pc", 0) ? String(", pc 0x" + String(p.getUInt("pc", 0), HEX)).c_str() : "",
                      s_pending ? " (not written yet: no card)" : "");
    }
    p.end();
    return true;
}
