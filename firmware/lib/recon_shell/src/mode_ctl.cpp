/**
 * mode_ctl.cpp - the Unified Blue modes' web pages, as console verbs.
 *
 * On the Recon no mode brings up an AP or a web server (rb_modectl.h
 * rb_webui_on): each mode is set up and run from its screen (app_blue.cpp),
 * from these verbs on USB and the Bluetooth console (the phone app), and the
 * Detector's filters and presets over the mesh as before. Every reply is one
 * line: OK / ERR for people, and a JSON line for programs (FOX, FOXNEAR, DET,
 * DETDEV, CAP, CAPFILE, CAPGET, CAPD, CAPEND). MESH.md lists them.
 *
 * Captures: when a PCAP or BLE SNIFF session stops, it is saved to the
 * microSD card (/sd/pcap/<mode>-NNNN.pcap, PCAP's 802.15.4 frames in
 * <mode>-NNNN-154.pcap) a piece per shell loop pass. `capget` sends a file
 * (or the stopped session itself, "ring:pcap", "ring:pcap154",
 * "ring:sniff") as base64 lines, paced to what USB and Bluetooth take, so
 * the phone app downloads it with no Wi-Fi. The card log's files (sd_log.h)
 * come the same way: `logget log/NNNN/<file>` (or capget with that name).
 * The crash recorder's files (rb_crash.h: /sd/crash, `crash files` lists them)
 * come with `capget crash/<file>`, on USB alone: a bulk read for a desktop tool
 * that never crowds the phone's Bluetooth link. `capdel <name>` deletes a card
 * file, `capdel *` every capture the board keeps (del_all).
 */
#include <Arduino.h>
#include <stdarg.h>
#include <Preferences.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "ouispy_exp.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "rb_capture.h"
#endif
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "mbedtls/base64.h"
#include "esp_rom_crc.h"

#include "mode_ctl.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "cap_del.h"
#endif
#include "map_tiles.h"
#include "rb_ble.h"
#include "rb_hooks.h"
#include "rb_modectl.h"
#include "shell.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "fox_probe.h"
#endif
#include "fox_sweep.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "fox_track.h"
#endif
#include "hdg.h"
#include "imu.h"
#include "sd_log.h"
#if defined(RB_DOOM) && RB_DOOM
#include "app_doom.h"
#include "doom_put.h"
#endif
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

/* Weak: an image without a mode links (each is in its mode's wrapper). */
extern bool fox_running(void) __attribute__((weak));
extern void fox_target(char out[18]) __attribute__((weak));
extern bool fox_set_target(const char *mac) __attribute__((weak));
extern bool fox_set_probe(const uint8_t *ssid, size_t n) __attribute__((weak));
extern int fox_signal(uint32_t *ago_ms) __attribute__((weak));
extern bool fox_tracking(void) __attribute__((weak));
extern int fox_nearby(RbFoxNear *out, int max, uint32_t within_ms) __attribute__((weak));
extern bool fox_buzzer(void) __attribute__((weak));
extern void fox_set_buzzer(bool on) __attribute__((weak));
extern bool fox_led(void) __attribute__((weak));
extern void fox_set_led(bool on) __attribute__((weak));
extern bool det_running(void) __attribute__((weak));
extern int det_filter_count(void) __attribute__((weak));
extern int det_preset_state(const char *name) __attribute__((weak));
extern int det_preset_remove(const char *name) __attribute__((weak));
extern const char *det_preset_name(int i) __attribute__((weak));
extern int det_device_count(void) __attribute__((weak));
extern int det_device(int i, RbDetDev *out) __attribute__((weak));
extern int det_alias(const char *mac, const char *alias) __attribute__((weak));
extern bool det_clear_devices(void) __attribute__((weak));
extern bool det_clear_filters(void) __attribute__((weak));
extern void det_session(int *live, bool *prev, uint32_t *prev_bytes) __attribute__((weak));
extern void det_clear_live(void) __attribute__((weak));
extern void det_clear_prev(void) __attribute__((weak));
extern int rb_det_preset(const char *name) __attribute__((weak));
extern int rb_det_filters_apply(uint8_t op, const uint8_t *rec, uint16_t len, uint8_t &skipped) __attribute__((weak));
extern int rb_det_filters_records(uint8_t *out, uint16_t max, bool desc) __attribute__((weak));
extern int flock_oui_count(void) __attribute__((weak));
extern bool flock_oui_get(int i, char out[9], bool *on, uint32_t *hits) __attribute__((weak));
extern int flock_oui_set(const char *prefix, bool on) __attribute__((weak));
extern int flock_hit_count(void) __attribute__((weak));
extern bool flock_hit(int i, RbFlockHit *out) __attribute__((weak));
extern bool pcapctl_running(void) __attribute__((weak));
extern bool pcapctl_status(RbCapStatus *st) __attribute__((weak));
extern bool pcapctl_session(const char *op) __attribute__((weak));
extern bool pcapctl_set(const char *key, const char *value) __attribute__((weak));
extern int pcapctl_get(char *out, size_t n) __attribute__((weak));
extern uint32_t pcapctl_size(int part) __attribute__((weak));
extern size_t pcapctl_read(int part, uint32_t off, uint8_t *buf, size_t n) __attribute__((weak));
extern bool snfctl_running(void) __attribute__((weak));
extern bool snfctl_status(RbCapStatus *st) __attribute__((weak));
extern bool snfctl_session(const char *op) __attribute__((weak));
extern bool snfctl_set(const char *key, const char *value) __attribute__((weak));
extern int snfctl_get(char *out, size_t n) __attribute__((weak));
extern uint32_t snfctl_size(int part) __attribute__((weak));
extern size_t snfctl_read(int part, uint32_t off, uint8_t *buf, size_t n) __attribute__((weak));

#define SD_DIR "/sd/pcap"

#if !OUISPY_EXP_PRUNE_SERVICES
/* ------------------------------------------------------- capture dispatch */
/* which 2: the all-radio capture's copy in memory (rb_capture.cpp), ring:cap */
bool cap_running(int which)
{
    if (which == 2) return rb_cap_ram_size() > 0;
    if (which == 0) return pcapctl_running && pcapctl_running();
    return snfctl_running && snfctl_running();
}
bool cap_status(int which, RbCapStatus *st)
{
    if (!cap_running(which)) return false;
    return which == 0 ? pcapctl_status(st) : snfctl_status(st);
}
bool cap_session(int which, const char *op)
{
    if (!cap_running(which)) return false;
    return which == 0 ? pcapctl_session(op) : snfctl_session(op);
}
bool cap_set(int which, const char *key, const char *value)
{
    if (!cap_running(which)) return false;
    return which == 0 ? pcapctl_set(key, value) : snfctl_set(key, value);
}
int cap_get(int which, char *out, size_t n)
{
    if (!cap_running(which)) return -1;
    return which == 0 ? pcapctl_get(out, n) : snfctl_get(out, n);
}
uint32_t cap_size(int which, int part)
{
    if (which == 2) return part ? 0 : rb_cap_ram_size();
    if (!cap_running(which)) return 0;
    return which == 0 ? pcapctl_size(part) : snfctl_size(part);
}
size_t cap_read(int which, int part, uint32_t off, uint8_t *buf, size_t n)
{
    if (which == 2) return part ? 0 : rb_cap_ram_read(off, buf, n);
    if (!cap_running(which)) return 0;
    return which == 0 ? pcapctl_read(part, off, buf, n) : snfctl_read(part, off, buf, n);
}

static const char *cap_id(int which) { return which == 0 ? "pcap" : which == 2 ? "cap" : "sniff"; }
#endif

/* ----------------------------------------------------------------- helpers */
static bool s_err;                  /* an ERR line went out (modectl_remote) */

static void errf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void errf(const char *fmt, ...)
{
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    s_err = true;
    Serial.printf("ERR %s\n", b);
}
/* JSON string body: quotes, backslashes and control bytes made safe. */
static void jesc(char *o, size_t n, const char *s)
{
    size_t j = 0;
    for (; s && *s && j + 2 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { o[j++] = '\\'; o[j++] = (char)c; }
        else if (c < 0x20 || c > 0x7e) o[j++] = '?';
        else o[j++] = (char)c;
    }
    o[j] = 0;
}

static void words(const String &rest, String &a, String &b)
{
    int s = rest.indexOf(' ');
    a = s < 0 ? rest : rest.substring(0, s);
    b = s < 0 ? String("") : rest.substring(s + 1);
    a.trim();
    b.trim();
}

#if !OUISPY_EXP_PRUNE_SERVICES
/* ----------------------------------------------------- the card: saving */
struct Saver {
    bool on;
    int which, part;
    uint32_t off, size;
    FILE *f;
    char path[64];
};
static Saver s_save;
static char s_lastSaved[40];
static uint8_t *s_buf;              /* PSRAM: 16 KB for card reads and writes */
#define BUF_N (16 * 1024)
static const char *s_lastState[2] = { "", "" };
static int s_nfiles = -1;           /* files in /sd/pcap, -1 = not counted */
static int s_seq = -1;              /* the next NNNN */

static bool buf_ready(void)
{
    if (!s_buf) s_buf = (uint8_t *)heap_caps_malloc(BUF_N, MALLOC_CAP_SPIRAM);
    return s_buf != nullptr;
}

static void count_files(void)
{
    s_nfiles = 0;
    int maxSeq = 0;
    shell_spi_lock();
    if (DIR *d = opendir(SD_DIR)) {
        while (dirent *de = readdir(d)) {
            const char *n = de->d_name;
            size_t l = strlen(n);
            if (l < 6 || strcasecmp(n + l - 5, ".pcap")) continue;
            s_nfiles++;
            const char *dash = strchr(n, '-');
            if (dash) { int q = atoi(dash + 1); if (q > maxSeq) maxSeq = q; }
        }
        closedir(d);
    }
    shell_spi_unlock();
    s_seq = maxSeq + 1;
}

static void save_start(int which)
{
    if (s_save.on || !map_sd_ready() || !buf_ready()) return;
    if (!cap_size(which, 0)) return;
    if (s_seq < 0) count_files();
    shell_spi_lock();
    mkdir(SD_DIR, 0775);
    shell_spi_unlock();
    s_save = Saver();
    s_save.which = which;
    snprintf(s_save.path, sizeof(s_save.path), SD_DIR "/%s-%04d.pcap", cap_id(which), s_seq);
    s_save.size = cap_size(which, 0);
    shell_spi_lock();
    s_save.f = fopen(s_save.path, "wb");
    shell_spi_unlock();
    if (!s_save.f) {
        errf("capture not saved: cannot write %s", s_save.path);
        return;
    }
    s_save.on = true;
    Serial.printf("[CAP] saving %s (%lu bytes)\n", s_save.path, (unsigned long)s_save.size);
}

static void save_finish(bool ok)
{
    shell_spi_lock();
    fclose(s_save.f);
    if (!ok) remove(s_save.path);
    shell_spi_unlock();
    s_save.f = nullptr;
    if (ok) {
        const char *base = strrchr(s_save.path, '/') + 1;
        Serial.printf("CAPFILE {\"name\":\"%s\",\"size\":%lu,\"saved\":true}\n", base, (unsigned long)s_save.size);
        strlcpy(s_lastSaved, base, sizeof(s_lastSaved));
        s_nfiles++;
    } else {
        errf("capture not saved (%s): the card stopped taking it", s_save.path);
    }
    /* PCAP's 802.15.4 frames go in their own file */
    if (ok && s_save.which == 0 && s_save.part == 0 && cap_size(0, 1)) {
        s_save.part = 1;
        s_save.off = 0;
        s_save.size = cap_size(0, 1);
        snprintf(s_save.path, sizeof(s_save.path), SD_DIR "/%s-%04d-154.pcap", cap_id(0), s_seq);
        shell_spi_lock();
        s_save.f = fopen(s_save.path, "wb");
        shell_spi_unlock();
        if (s_save.f) return;
    }
    s_save.on = false;
    s_seq++;
}

static void save_step(void)
{
    if (!s_save.on) return;
    uint32_t want = s_save.size - s_save.off;
    if (want > BUF_N) want = BUF_N;
    size_t got = want ? cap_read(s_save.which, s_save.part, s_save.off, s_buf, want) : 0;
    if (!got) {                         /* done, or the session left STOPPED */
        save_finish(s_save.off >= s_save.size && s_save.size);
        return;
    }
    shell_spi_lock();
    bool ok = fwrite(s_buf, 1, got, s_save.f) == got;
    shell_spi_unlock();
    if (!ok) { save_finish(false); return; }
    s_save.off += got;
    if (s_save.off >= s_save.size) save_finish(true);
}

/* -------------------------------------------- the card: sending a file */
struct Xfer {
    bool on;
    bool usbOnly;                   /* a crash/ file: USB alone, never the Bluetooth console */
    char name[48];
    int which, part;                /* ring source; which < 0 = a card file */
    FILE *f;
    uint32_t off, end, start, crc;
    uint32_t bufOff, bufLen;        /* what s_xbuf holds */
    uint32_t lastMs;
};
static Xfer s_x;
static uint8_t *s_xbuf;
#define XBUF_N 4096
#define XLINE  240                  /* raw bytes per CAPD line (320 base64) */
#define CRASH_DIR "/sd/crash"       /* the crash recorder's folder (rb_crash.h) */

/* A transfer's CAPGET / CAPEND / CAPERR line: on every console that listens, or on USB
 * alone for a crash/ file. */
static void xfer_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void xfer_say(const char *fmt, ...)
{
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof(b)) n = sizeof(b) - 1;
    if (s_x.usbOnly) rb_out_usb_wait((const uint8_t *)b, (size_t)n, 200);
    else Serial.write((const uint8_t *)b, (size_t)n);
}

static bool ring_source(const char *name, int *which, int *part)
{
    if (!strcmp(name, "ring:pcap")) { *which = 0; *part = 0; return true; }
    if (!strcmp(name, "ring:pcap154")) { *which = 0; *part = 1; return true; }
    if (!strcmp(name, "ring:sniff")) { *which = 1; *part = 0; return true; }
    if (!strcmp(name, "ring:cap")) { *which = 2; *part = 0; return true; }
    return false;
}

static bool safe_name(const char *n)
{
    if (!*n || strlen(n) > 36) return false;
    for (const char *p = n; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_' && *p != '.') return false;
    return strstr(n, "..") == nullptr;
}

static void xfer_end(const char *err)
{
    if (s_x.f) {
        shell_spi_lock();
        fclose(s_x.f);
        shell_spi_unlock();
        s_x.f = nullptr;
    }
    if (err) xfer_say("CAPERR {\"name\":\"%s\",\"off\":%lu,\"error\":\"%s\"}\n", s_x.name, (unsigned long)s_x.off, err);
    else
        xfer_say("CAPEND {\"name\":\"%s\",\"off\":%lu,\"len\":%lu,\"crc\":%lu}\n", s_x.name, (unsigned long)s_x.start,
                 (unsigned long)(s_x.end - s_x.start), (unsigned long)s_x.crc);
    s_x.on = false;
}

static void xfer_start(const char *name, uint32_t off, uint32_t len)
{
    if (s_x.on) xfer_end("replaced by a new capget");
    if (!s_xbuf && !(s_xbuf = (uint8_t *)heap_caps_malloc(XBUF_N, MALLOC_CAP_SPIRAM))) {
        errf("capget: no memory");
        return;
    }
    s_x = Xfer();
    strlcpy(s_x.name, name, sizeof(s_x.name));
    uint32_t size = 0;
    if (ring_source(name, &s_x.which, &s_x.part)) {
        size = cap_size(s_x.which, s_x.part);
        if (!size) {
            errf("capget %s: no stopped %s session (stop it first)", name, cap_id(s_x.which));
            return;
        }
    } else {
        s_x.which = -1;
        char p[64];
        if (!strncmp(name, "crash/", 6)) {      /* the crash recorder's files (rb_crash.h): USB alone */
            if (!rb_out.usb()) { errf("capget %s: crash files go over USB only (no host on USB)", name); return; }
            if (!safe_name(name + 6)) { errf("capget: bad file name (crash/<file>)"); return; }
            snprintf(p, sizeof(p), CRASH_DIR "/%s", name + 6);
            s_x.usbOnly = true;
        } else if (!strncmp(name, "log/", 4)) { /* the card log's files (sd_log.h) */
            if (!sdlog_path(name, p, sizeof(p))) { errf("logget: bad name (log/NNNN/<file>)"); return; }
            sdlog_sync_open();                  /* what the log wrote so far, on the card */
        } else {
            if (!safe_name(name)) { errf("capget: bad file name"); return; }
            snprintf(p, sizeof(p), SD_DIR "/%s", name);
        }
        if (!map_sd_ready()) { errf("capget: no card"); return; }
        struct stat st;
        shell_spi_lock();
        if (!stat(p, &st)) {
            size = (uint32_t)st.st_size;
            s_x.f = fopen(p, "rb");
        }
        shell_spi_unlock();
        if (!s_x.f) { errf("capget %s: no such file", name); return; }
    }
    if (off > size) off = size;
    if (!len || len > size - off) len = size - off;
    s_x.start = s_x.off = off;
    s_x.end = off + len;
    s_x.lastMs = millis();
    s_x.on = true;
    xfer_say("CAPGET {\"name\":\"%s\",\"size\":%lu,\"off\":%lu,\"len\":%lu}\n", name, (unsigned long)size,
             (unsigned long)off, (unsigned long)len);
    if (!len) xfer_end(nullptr);
}

/* Room for one more CAPD line on every console that listens (a crash/ file: USB alone). */
static bool line_room(void)
{
    if (s_x.usbOnly) return rb_out_usb_room() >= 512;
    if (rb_out.usb() && rb_out_usb_room() < 400) return false;
    if (rb_ble_ready() && rb_ble_room() < 8 * 1024) return false;
    return true;
}

static void xfer_step(void)
{
    if (!s_x.on) return;
    uint32_t now = millis();
    for (int lines = 0; lines < 24 && s_x.off < s_x.end; ++lines) {
        if (!line_room()) {
            if (now - s_x.lastMs > 20000) xfer_end("console stalled");
            return;
        }
        /* refill the read buffer */
        if (s_x.off < s_x.bufOff || s_x.off >= s_x.bufOff + s_x.bufLen) {
            uint32_t want = s_x.end - s_x.off;
            if (want > XBUF_N) want = XBUF_N;
            size_t got = 0;
            if (s_x.which >= 0) {
                got = cap_read(s_x.which, s_x.part, s_x.off, s_xbuf, want);
            } else {
                shell_spi_lock();
                if (!fseek(s_x.f, (long)s_x.off, SEEK_SET)) got = fread(s_xbuf, 1, want, s_x.f);
                shell_spi_unlock();
            }
            if (!got) { xfer_end("read failed (session restarted or card removed)"); return; }
            s_x.bufOff = s_x.off;
            s_x.bufLen = (uint32_t)got;
        }
        uint32_t i = s_x.off - s_x.bufOff;
        uint32_t n = s_x.bufLen - i;
        if (n > XLINE) n = XLINE;
        if (n > s_x.end - s_x.off) n = s_x.end - s_x.off;
        unsigned char b64[XLINE * 4 / 3 + 8];
        size_t bl = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &bl, s_xbuf + i, n);
        b64[bl] = 0;
        if (s_x.usbOnly) {
            char pre[24];
            snprintf(pre, sizeof(pre), "CAPD %lu ", (unsigned long)s_x.off);
            rb_out_usb_line(pre, (const char *)b64, bl);
        } else {
            Serial.printf("CAPD %lu %s\n", (unsigned long)s_x.off, (const char *)b64);
        }
        s_x.crc = esp_rom_crc32_le(s_x.crc, s_xbuf + i, n);
        s_x.off += n;
        s_x.lastMs = now;
    }
    if (s_x.off >= s_x.end) xfer_end(nullptr);
}

static void list_files(void)
{
    int n = 0;
    for (int w = 0; w < 2; ++w)
        for (int part = 0; part < (w == 0 ? 2 : 1); ++part) {
            uint32_t sz = cap_size(w, part);
            if (!sz) continue;
            Serial.printf("CAPFILE {\"name\":\"ring:%s%s\",\"size\":%lu,\"ring\":true}\n", w == 0 ? "pcap" : "sniff",
                          part ? "154" : "", (unsigned long)sz);
            n++;
        }
    if (uint32_t sz = cap_size(2, 0)) {
        Serial.printf("CAPFILE {\"name\":\"ring:cap\",\"size\":%lu,\"ring\":true}\n", (unsigned long)sz);
        n++;
    }
    if (map_sd_ready()) {
        struct E { char name[40]; uint32_t size; };
        int cnt = 0;
        shell_spi_lock();
        if (DIR *d = opendir(SD_DIR)) {
            while (dirent *de = readdir(d)) {
                if (!capdel_is_capture(de->d_name)) continue;   /* what capdel * takes (cap_del.h) */
                char p[64];
                snprintf(p, sizeof(p), SD_DIR "/%s", de->d_name);
                struct stat st;
                uint32_t sz = stat(p, &st) ? 0 : (uint32_t)st.st_size;
                char line[120];
                snprintf(line, sizeof(line), "CAPFILE {\"name\":\"%s\",\"size\":%lu}\n", de->d_name, (unsigned long)sz);
                shell_spi_unlock();          /* the console can wait; the panel must not */
                Serial.print(line);
                shell_spi_lock();
                cnt++;
            }
            closedir(d);
        }
        shell_spi_unlock();
        s_nfiles = cnt;
        n += cnt;
        Serial.printf("OK capfiles %d (card)\n", n);
    } else {
        Serial.printf("OK capfiles %d (no card)\n", n);
    }
}

/* ------------------------------------------------- the card: deleting */
/* Why a card capture file must stay now, or nullptr. The card's FAT keeps no lock on an open
 * file (CONFIG_FATFS_FS_LOCK 0): one removed while it is written is written on into clusters
 * the card has freed, so the file the running capture writes, and one being saved, stay. */
static const char *card_busy(const char *name)
{
    if (rb_cap_on() && !strcmp(name, rb_cap_file())) return "being written";
    if (s_save.on && !strcmp(name, strrchr(s_save.path, '/') + 1)) return "being saved";
    return nullptr;
}

/* A transfer of that card file ends: the file goes. */
static void xfer_drop(const char *name)
{
    if (s_x.on && s_x.which < 0 && !strcmp(s_x.name, name)) xfer_end("deleted");
}

/* One card capture file off the card: 0 gone, 1 not there, -1 the card refused. */
static int card_remove(const char *name)
{
    char p[64];
    snprintf(p, sizeof(p), SD_DIR "/%s", name);
    shell_spi_lock();
    int r = remove(p) == 0 ? 0 : errno == ENOENT ? 1 : -1;
    shell_spi_unlock();
    if (r == 0 && s_nfiles > 0) s_nfiles--;
    if (r >= 0 && !strcmp(s_lastSaved, name)) s_lastSaved[0] = 0;
    return r;
}

/* A save under way stops, its file unfinished gone (capdel *: its session goes too). */
static void save_drop(void)
{
    if (!s_save.on) return;
    shell_spi_lock();
    if (s_save.f) fclose(s_save.f);
    remove(s_save.path);
    shell_spi_unlock();
    s_save.f = nullptr;
    s_save.on = false;
    s_seq++;
}

/* `capdel *`: every capture this board keeps, in one command (`*` is no file's name: safe_name
 * refuses it, and so does FAT). At once: a transfer of a capture ends, a save under way stops
 * (its file unfinished), the all-radio capture's copy in memory goes (ring:cap: all an OUI SPY
 * keeps), and the PCAP and BLE SNIFF modes' stopped sessions (ring:pcap, ring:pcap154,
 * ring:sniff). Then the card's capture files, every one capfiles lists (cap-, pcap-, sniff-), go
 * a few a shell loop pass, as a save does (cap_del.h: the names, the passes, the lines). What is
 * being written stays: the running capture's file and its copy in memory (card_busy).
 *   CAPDEL {"deleted":n,"left":m}       once a second while card files are left
 *   CAPDEL {"deleted":n,"left":0,"failed":f,"kept":[{"name":"..","why":".."}],"done":true}
 *   OK capdel * <n> deleted[, <k> kept (<name> <why>, ...)][, <f> failed] */
struct DelBox {                     /* PSRAM, taken at the first capdel *: internal RAM is Bluetooth's */
    bool on;
    uint32_t sayMs;
    CapDel d;
    char line[CAPDEL_LINE];
};
static DelBox *s_del;

static bool del_on(void) { return s_del && s_del->on; }
static int del_remove(const char *name)
{
    xfer_drop(name);
    return card_remove(name);
}
static bool del_ready(void) { return map_sd_ready(); }
static uint32_t del_ms(void) { return millis(); }
static void *del_grow(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
static const CapDelCard k_delCard = { card_busy, del_remove, del_ready, del_ms };

/* The card files, a few a pass (25 ms of the card at most), then the last lines. */
static void del_step(void)
{
    if (!del_on()) return;
    DelBox &b = *s_del;
    if (capdel_step(&b.d, &k_delCard, 25)) {
        b.on = false;
        heap_caps_free(b.d.names);
        b.d.names = nullptr;
        capdel_done_line(&b.d, b.line, sizeof b.line);
        Serial.println(b.line);
        capdel_ok_line(&b.d, b.line, sizeof b.line);
        Serial.println(b.line);
        return;
    }
    if (millis() - b.sayMs >= 1000) {
        b.sayMs = millis();
        capdel_progress_line(&b.d, b.line, sizeof b.line);
        Serial.println(b.line);
    }
}

static void del_all(void)
{
    if (del_on()) { errf("capdel *: deleting already (%d left)", s_del->d.n - s_del->d.i); return; }
    if (!s_del && !(s_del = (DelBox *)heap_caps_malloc(sizeof(DelBox), MALLOC_CAP_SPIRAM))) {
        errf("capdel *: no memory");
        return;
    }
    memset(s_del, 0, sizeof(DelBox));
    CapDel &d = s_del->d;
    /* a transfer of a capture ends (a crash/ or log/ file's goes on), a save under way stops */
    if (s_x.on && (s_x.which >= 0 || !strchr(s_x.name, '/'))) xfer_end("deleted");
    save_drop();
    /* in memory */
    if (rb_cap_ram_size()) {
        if (rb_cap_on()) capdel_keep(&d, "ring:cap", "recording");
        else if (rb_cap_ram_delete()) d.gone++;
    }
    for (int w = 0; w < 2; ++w) {
        int parts = (cap_size(w, 0) ? 1 : 0) + (w == 0 && cap_size(0, 1) ? 1 : 0);
        if (!parts) continue;                   /* none stopped: one recording is not listed */
        if (cap_session(w, "discard")) d.gone += parts;
        else capdel_keep(&d, w == 0 ? "ring:pcap" : "ring:sniff", "being downloaded");
    }
    /* on the card: the names first (a directory changed while it is read can skip some) */
    if (map_sd_ready()) {
        shell_spi_lock();
        if (DIR *dir = opendir(SD_DIR)) {
            while (dirent *de = readdir(dir)) {
                if (!capdel_is_capture(de->d_name)) continue;
                if (!capdel_add(&d, de->d_name, del_grow)) break;   /* no room: the rest at the next capdel * */
                if (d.n % 16 == 0) {            /* the panel shares the bus: it draws between */
                    shell_spi_unlock();
                    shell_spi_lock();
                }
            }
            closedir(dir);
        }
        shell_spi_unlock();
    }
    s_del->on = true;
    s_del->sayMs = millis() - 1000;             /* not done in this pass: say so at once */
    del_step();                                 /* a few files, or all of them, now */
}

/* -------------------------------------------------------------- status */
/* FOX {"target","rssi","ago","tracking","buzzer","led","sweep"} and, while a probe hunt runs
 * (fox_probe.h), "probe","pmac","pago" after them (fox_probe_core.h fp_fmt_fox). */
static void fox_line(void)
{
    char t[18] = "";
    uint32_t ago = 0;
    fox_target(t);
    int r = fox_signal(&ago);
    fp_name_t nm;
    bool probe = fox_probe_name(&nm);
    char pmac[18] = "";
    long pago = -1;
    if (probe) fox_probe_last(pmac, &pago);
    fp_fox_t f = { t, r, (unsigned long)ago, fox_tracking(), fox_buzzer(), fox_led(), fsw_one_turn() ? "once" : "continuous",
                   probe ? &nm : nullptr, pmac, pago };
    char line[FP_FOX_MAX];
    int n = fp_fmt_fox(line, sizeof line, &f);
    if (n > 0) Serial.write((const uint8_t *)line, (size_t)n);
}
#endif

static void det_line(void)
{
    int live = 0;
    bool prev = false;
    uint32_t pb = 0;
    det_session(&live, &prev, &pb);
    String presets;
    for (int i = 0; det_preset_name(i); ++i) {
        if (i) presets += ',';
        presets += '"';
        presets += det_preset_name(i);
        presets += "\":";
        presets += det_preset_state(det_preset_name(i)) == 1 ? "true" : "false";
    }
    Serial.printf("DET {\"filters\":%d,\"devices\":%d,\"live\":%d,\"prev\":%s,\"prev_bytes\":%lu,\"presets\":{%s}}\n",
                  det_filter_count(), det_device_count(), live, prev ? "true" : "false", (unsigned long)pb,
                  presets.c_str());
}

#if !OUISPY_EXP_PRUNE_SERVICES
static void cap_line(int which)
{
    RbCapStatus st;
    cap_status(which, &st);
    char cfg[400];
    if (cap_get(which, cfg, sizeof(cfg)) < 0) cfg[0] = 0;
    char sd[32];
    modectl_sd_state(sd, sizeof(sd));
    Serial.printf("CAP {\"m\":\"%s\",\"state\":\"%s\",\"total\":%lu,\"pps\":%lu,\"dropped\":%lu,\"bytes\":%lu,"
                  "\"bytes154\":%lu,\"cap\":%lu,\"chan\":%d,\"sd\":\"%s\",\"saved\":\"%s\",\"cfg\":{%s}}\n",
                  cap_id(which), st.state, (unsigned long)st.total, (unsigned long)st.pps, (unsigned long)st.dropped,
                  (unsigned long)st.bytes, (unsigned long)st.bytes2, (unsigned long)st.cap, st.chan, sd, s_lastSaved,
                  cfg);
}

void modectl_sd_state(char *out, size_t n)
{
    if (s_save.on) {
        snprintf(out, n, "SAVING %lu%%", (unsigned long)(s_save.size ? (uint64_t)s_save.off * 100 / s_save.size : 0));
        return;
    }
    if (del_on()) { snprintf(out, n, "DELETING %d", s_del->d.n - s_del->d.i); return; }
    if (!map_sd_ready()) { snprintf(out, n, "NO CARD"); return; }
    if (s_nfiles < 0) count_files();
    snprintf(out, n, "SD %d FILE%s", s_nfiles, s_nfiles == 1 ? "" : "S");
}

const char *modectl_last_saved(void) { return s_lastSaved; }

bool modectl_card_busy(void) { return s_save.on || (s_x.on && s_x.f) || del_on(); }
void modectl_card_new(void) { s_nfiles = s_seq = -1; s_lastSaved[0] = 0; }
#else
void modectl_sd_state(char *out, size_t n) { snprintf(out, n, "NO CARD"); }
const char *modectl_last_saved(void) { return ""; }
bool modectl_card_busy(void) { return false; }
void modectl_card_new(void) {}
#endif

/* --------------------------------------------------------------- verbs */
static bool not_running(const char *mode)
{
    errf("%s is not the running mode (blue %s starts it)", mode,
                  !strcmp(mode, "fox") ? "foxhunter" : !strcmp(mode, "det") ? "detector" :
                  !strcmp(mode, "sniff") ? "blesniff" : mode);
    return true;
}

#if !OUISPY_EXP_PRUNE_SERVICES
/* fox target probe <ssid> | probehex <hex>: the rest of the line after "probe " is the network's
 * name, spaces kept (the console trims only the line's own ends; a name that ends in a space, or
 * holds a byte a line can't carry, goes as hex). False with neither form (a MAC, "-"). */
static bool fox_probe_verb(const String &b)
{
    bool text = b.startsWith("probe ") || b == "probe";
    bool hex = b.startsWith("probehex ") || b == "probehex";
    if (!text && !hex) return false;
    fp_name_t nm;
    bool ok;
    if (hex) {
        String h = b.substring(8);
        h.trim();
        ok = fp_from_hex(&nm, h.c_str(), h.length());
    } else {
        ok = b.length() > 6 && fp_from_text(&nm, b.c_str() + 6, b.length() - 6);
    }
    if (!ok) {
        errf("usage: fox target <mac> | probe <ssid> | probehex <hex> (- clears)");
        return true;
    }
    if (!fox_set_probe || !fox_set_probe(nm.b, nm.n)) return not_running("fox");
    char shown[FP_SHOW_MAX];                   /* the name as the line can carry it (the FOX line has it exactly) */
    fp_text(shown, sizeof shown, nm.b, nm.n);
    Serial.printf("OK fox target probe %s\n", shown);
    fox_line();
    return true;
}

static bool fox_verb(const String &rest)
{
    String a, b;
    words(rest, a, b);
    /* fox sweep mode [once|continuous]: the live sweep's length, a setting kept whatever runs */
    if (a == "sweep" && b.startsWith("mode")) {
        String v = b.substring(4);
        v.trim();
        if (v == "once" || v == "1") fsw_set_one_turn(true);
        else if (v == "continuous" || v == "0") fsw_set_one_turn(false);
        else if (v.length()) { errf("usage: fox sweep mode [once|continuous]"); return true; }
        Serial.printf("OK fox sweep mode %s\n", fsw_one_turn() ? "once" : "continuous");
        return true;
    }
    /* fox track, fox est: whatever is hunted (Foxhunter's target, or FPV's or the SDR's hunt on the
     * Recon's screen), so not only while Foxhunter runs (fox_track.cpp) */
    if (a == "track") return fox_track_console(b);
    if (a == "est") {
        if (b.length()) { errf("usage: fox est"); return true; }
        fox_track_est_line();
        return true;
    }
    /* fox sweep north <deg>|-: true north by hand (the Recon faces <deg> true now; - forgets it),
     * for the sweeps' true bearings and the heading the app draws (hdg.cpp) alike, so whatever runs */
    if (a == "sweep" && b.startsWith("north")) {
        if (!imu_ok()) { errf("fox sweep: no IMU on this board"); return true; }
        String v = b.substring(5);
        v.trim();
        if (v == "-") {
            fsw_clear_north();
            Serial.println("OK fox sweep north none");
        } else if (v.length() && (isdigit((unsigned char)v[0]) || v[0] == '.')) {
            float d = v.toFloat();
            if (d < 0 || d >= 360) { errf("fox sweep north: 0-359 (deg true the Recon faces now)"); return true; }
            fsw_set_north(d);
            Serial.printf("OK fox sweep north %.0f\n", d);
        } else {
            errf("usage: fox sweep north <deg>|-");
            return true;
        }
        fsw_line();
        fsw_geo_line();
        return true;
    }
    if (!fox_running || !fox_running()) return not_running("fox");
    if (a == "" || a == "status") { fox_line(); return true; }
    if (a == "target") {
        if (!b.length()) { errf("usage: fox target <mac> | probe <ssid> | probehex <hex> (- clears)"); return true; }
        if (fox_probe_verb(b)) return true;   /* probe <ssid> | probehex <hex>: a probe hunt */
        if (!fox_set_target(b.c_str())) { errf("fox target: not a MAC (aa:bb:cc:dd:ee:ff)"); return true; }
        char t[18];
        fox_target(t);
        Serial.printf("OK fox target %s\n", t[0] ? t : "none");
        fox_line();
        return true;
    }
    if (a == "near") {
        int secs = b.length() ? b.toInt() : 30;
        if (secs < 1 || secs > 600) secs = 30;
        RbFoxNear *l = (RbFoxNear *)heap_caps_malloc(sizeof(RbFoxNear) * 40, MALLOC_CAP_SPIRAM);
        if (!l) { errf("fox near: no memory"); return true; }
        int n = fox_nearby(l, 40, (uint32_t)secs * 1000);
        for (int i = 0; i < n; ++i) {
            char nm[44];
            jesc(nm, sizeof(nm), l[i].name);
            Serial.printf("FOXNEAR {\"mac\":\"%s\",\"rssi\":%d,\"ago\":%lu,\"name\":\"%s\"}\n", l[i].mac, l[i].rssi,
                          (unsigned long)l[i].ago_ms, nm);
        }
        free(l);
        Serial.printf("OK fox near %d\n", n);
        return true;
    }
    if (a == "buzzer" || a == "led") {
        if (b != "0" && b != "1") { errf("usage: fox %s 0|1", a.c_str()); return true; }
        if (a == "buzzer") fox_set_buzzer(b == "1");
        else fox_set_led(b == "1");
        Serial.printf("OK fox %s %s\n", a.c_str(), b == "1" ? "on" : "off");
        fox_line();
        return true;
    }
    if (a == "sweep") {
        /* the spin sweep (fox_sweep.h): start, stop, clear, or its state */
        if (b == "start" || b == "1") {
            if (!imu_ok()) { errf("fox sweep: no IMU on this board"); return true; }
            char t[18];
            fox_hunt_id(t);                    /* a MAC target or a probe hunt */
            if (!t[0]) { errf("fox sweep: no target (fox target <mac> | probe <ssid>)"); return true; }
            fsw_start();
            Serial.println("OK fox sweep start");
        } else if (b == "stop" || b == "0") {
            fsw_stop();
            Serial.println("OK fox sweep stop");
        } else if (b == "clear") {
            fsw_clear();
            Serial.println("OK fox sweep clear");
        } else if (b == "lines") {             /* forget the bearing lines (the crossing) */
            fsw_log_clear();
            Serial.println("OK fox sweep lines");
        } else if (b.length() && b != "status") {   /* (north: above, whatever runs) */
            errf("usage: fox sweep [start|stop|clear|lines|north <deg>|-|mode once|continuous|status]");
            return true;
        }
        fsw_line();
        fsw_geo_line();
        return true;
    }
    errf("usage: fox [status|target <mac>|probe <ssid>|probehex <hex>|-|near [secs]|buzzer 0|1|led 0|1|sweep [start|stop|clear]|track [since <i>|clear]|est]");
    return true;
}
#endif

/* FLOCK-YOU: its OUI prefixes (each on or off, saved; hits since boot) and
 * this session's catches. Works whether the mode runs or not, except hits. */
static bool flock_verb(const String &rest)
{
    if (!flock_oui_count) { errf("flock: not in this image"); return true; }
    String a, b;
    words(rest, a, b);
    if (a == "" || a == "ouis" || a == "status") {
        int off = 0, n = flock_oui_count();
        for (int i = 0; i < n; ++i) {
            char o[9];
            bool on;
            uint32_t h;
            if (!flock_oui_get(i, o, &on, &h)) break;
            if (!on) ++off;
            Serial.printf("FLOCKOUI {\"i\":%d,\"oui\":\"%s\",\"on\":%s,\"hits\":%lu}\n", i, o, on ? "true" : "false",
                          (unsigned long)h);
        }
        Serial.printf("OK flock ouis %d (%d off)\n", n, off);
        return true;
    }
    if (a == "oui") {
        String st, pre;
        words(b, st, pre);
        if ((st != "on" && st != "off") || !pre.length()) { errf("usage: flock oui on|off <aa:bb:cc|all>"); return true; }
        int r = flock_oui_set(pre.c_str(), st == "on");
        if (r < 0) errf("flock oui: %s is not on the list (flock ouis)", pre.c_str());
        else Serial.printf("OK flock oui %s %s (%d)\n", pre.c_str(), st.c_str(), r);
        return true;
    }
    if (a == "hits") {
        RbFlockHit h;
        int n = 0;
        for (int i = 0; flock_hit && flock_hit(i, &h); ++i, ++n) {
            char ss[70];
            jesc(ss, sizeof(ss), h.ssid);
            Serial.printf("FLOCKHIT {\"mac\":\"%s\",\"method\":\"%s\",\"tier\":%u,\"rssi\":%d,\"count\":%u,\"ago\":%lu,\"ssid\":\"%s\"}\n",
                          h.mac, h.method, h.tier, h.rssi, h.count, (unsigned long)h.ago_ms, ss);
        }
        Serial.printf("OK flock hits %d\n", n);
        return true;
    }
    errf("usage: flock [ouis|oui on|off <aa:bb:cc|all>|hits]");
    return true;
}

static bool det_verb(const String &rest)
{
    String a, b;
    words(rest, a, b);
    if ((!det_running || !det_running()) && (a == "filters" || a == "rmfilter")) {
        errf("det %s: the Detector is not running (blue detector starts it)", a.c_str());
        return true;
    }
    if (!det_running || !det_running()) return not_running("det");
    if (a == "" || a == "status" || a == "presets") { det_line(); return true; }
    if (a == "preset" || a == "unpreset") {
        if (!b.length()) { errf("usage: det %s <name>", a.c_str()); return true; }
        int r = a == "preset" ? (rb_det_preset ? rb_det_preset(b.c_str()) : -1) : det_preset_remove(b.c_str());
        if (r == -2) errf("det %s: unknown preset %s", a.c_str(), b.c_str());
        else if (r == -3) errf("det %s: %s has nothing a BLE detector can match", a.c_str(), b.c_str());
        else if (r == -4) errf("det %s: the scan would not stop for it, nothing changed: try again", a.c_str());
        else if (r < 0) errf("det %s failed", a.c_str());
        else Serial.printf("OK det %s %s %d filter%s %s\n", a.c_str(), b.c_str(), r, r == 1 ? "" : "s",
                           a == "preset" ? "added" : "removed");
        det_line();
        return true;
    }
    if (a == "devices") {
        RbDetDev d;
        int n = 0;
        for (int i = 0; det_device(i, &d); ++i, ++n) {
            char al[70], fl[100];
            jesc(al, sizeof(al), d.alias);
            jesc(fl, sizeof(fl), d.filter);
            Serial.printf("DETDEV {\"mac\":\"%s\",\"rssi\":%d,\"ago\":%lu,\"alias\":\"%s\",\"filter\":\"%s\"}\n", d.mac,
                          d.rssi, (unsigned long)d.ago_ms, al, fl);
        }
        Serial.printf("OK det devices %d\n", n);
        return true;
    }
    if (a == "alias") {
        String mac, text;
        words(b, mac, text);
        if (text == "-") text = "";
        if (text.length() > 32) text = text.substring(0, 32);
        int done = det_alias ? det_alias(mac.c_str(), text.c_str()) : 0;
        if (done < 0) { errf("det alias: the list is full (32 names), clear one first"); return true; }
        if (!done) { errf("usage: det alias <mac> <name> (- clears)"); return true; }
        Serial.printf("OK det alias %s %s\n", mac.c_str(), text.length() ? text.c_str() : "cleared");
        return true;
    }
    if (a == "filters" || a == "rmfilter") {
        /* one record a filter: type, full, idLen, descLen, id, desc (rb_det_filters_records) */
        if (!rb_det_filters_records) { errf("det %s: not in this image", a.c_str()); return true; }
        uint8_t *buf = (uint8_t *)malloc(4096);
        int n = buf ? rb_det_filters_records(buf, 4096, true) : -1;
        if (n < 0) { free(buf); errf("det %s failed", a.c_str()); return true; }
        int want = a == "rmfilter" ? (b.length() ? b.toInt() : -1) : -2;
        if (a == "rmfilter" && (want < 0 || !isdigit((unsigned char)b[0]))) { free(buf); errf("usage: det rmfilter <i> (det filters lists them)"); return true; }
        int i = 0, off = 0;
        bool done = false;
        while (off + 4 <= n) {
            uint8_t type = buf[off], idLen = buf[off + 2], dLen = buf[off + 3];
            int rl = 4 + idLen + dLen;
            if (off + rl > n) break;
            if (want == -2) {
                char id[20], d[52], ide[40], de[110];
                memcpy(id, buf + off + 4, idLen); id[idLen] = 0;
                memcpy(d, buf + off + 4 + idLen, dLen); d[dLen] = 0;
                jesc(ide, sizeof(ide), id);
                jesc(de, sizeof(de), d);
                Serial.printf("DETFLT {\"i\":%d,\"type\":%u,\"id\":\"%s\",\"desc\":\"%s\"}\n", i, type, ide, de);
            } else if (i == want) {
                uint8_t skipped = 0;
                int r = rb_det_filters_apply ? rb_det_filters_apply(RB_FOP_DEL, buf + off, (uint16_t)rl, skipped) : -1;
                if (r > 0) Serial.printf("OK det rmfilter %d\n", want);
                else if (r == -4) errf("det rmfilter %d: the scan would not stop for it, nothing changed: try again", want);
                else errf("det rmfilter %d failed", want);
                done = true;
                break;
            }
            off += rl;
            ++i;
        }
        free(buf);
        if (want == -2) Serial.printf("OK det filters %d\n", i);
        else if (!done) errf("det rmfilter: no filter %d (det filters lists %d)", want, i);
        det_line();
        return true;
    }
    if (a == "cleardevices" || a == "clearfilters") {
        bool dev = a == "cleardevices";
        if (dev ? det_clear_devices() : det_clear_filters()) Serial.printf("OK det %s cleared\n", dev ? "devices" : "filters");
        else errf("det %s: the scan would not stop for it, nothing changed: try again", a.c_str());
        det_line();
        return true;
    }
    if (a == "clearlive") { det_clear_live(); Serial.println("OK det live session cleared"); det_line(); return true; }
    if (a == "clearprev") { det_clear_prev(); Serial.println("OK det previous session cleared"); det_line(); return true; }
    errf("usage: det [status|preset <name>|unpreset <name>|devices|alias <mac> <name|->|cleardevices|"
                   "clearfilters|filters|rmfilter <i>|clearlive|clearprev]");
    return true;
}

#if !OUISPY_EXP_PRUNE_SERVICES
static bool cap_verb(int which, const String &rest)
{
    const char *id = cap_id(which);
    if (!cap_running(which)) return not_running(id);
    String a, b;
    words(rest, a, b);
    if (a == "" || a == "status") { cap_line(which); return true; }
    if (a == "record" || a == "pause" || a == "resume" || a == "stop" || a == "clear") {
        RbCapStatus st;
        cap_status(which, &st);
        const char *from = st.state;
        if (!cap_session(which, a.c_str())) {
            errf("%s %s: not from %s", id, a.c_str(), from);
            return true;
        }
        Serial.printf("OK %s %s\n", id, a.c_str());
        cap_line(which);
        return true;
    }
    if (a == "set" || a == "reset") {
        String k, v;
        words(b, k, v);
        if (a == "reset") k = "reset";
        if (!cap_set(which, k.c_str(), v.c_str())) {
            errf("%s set %s: unknown key or bad value (%s)", id, k.c_str(),
                          which == 0 ? "mode lock|hop, chan 1-14, hopmask 0x1-0x3fff, dwell 100-2000, ftmask 1-7, "
                                       "bssids <list|->, ouis <list|->"
                                     : "window 10-2000, interval 20-4000, ftmask 1-255");
            return true;
        }
        Serial.printf("OK %s %s %s\n", id, k.c_str(), v.c_str());
        cap_line(which);
        return true;
    }
    if (a == "save") {
        if (!cap_size(which, 0)) { errf("%s save: stop a session with frames in it first", id); return true; }
        if (!map_sd_ready()) { errf("%s save: no card", id); return true; }
        if (s_save.on) { errf("%s save: a save is running", id); return true; }
        save_start(which);
        Serial.printf("OK %s save started\n", id);
        return true;
    }
    errf("usage: %s [status|record|pause|resume|stop|clear|set <key> <value>|reset|save]", id);
    return true;
}
#endif

bool modectl_console(const String &verb, const String &rest)
{
    if (sdlog_console(verb, rest)) return true;   /* log, logfiles, logdel (sd_log.cpp) */
    if (verb == "webui") {
        if (rest == "0" || rest == "1") {
            rb_set_webui(rest == "1");
            Serial.printf("OK webui %s (applies when a mode starts: restart it)\n", rest == "1" ? "on" : "off");
        } else if (rest.length()) {
            errf("usage: webui 0|1");
        } else {
            wifi_mode_t m = WIFI_MODE_NULL;
            esp_wifi_get_mode(&m);
            Serial.printf("OK webui %s (radio %s)\n", rb_webui_on() ? "on" : "off",
                          m == WIFI_MODE_STA ? "sta" : m == WIFI_MODE_AP ? "AP" : m == WIFI_MODE_APSTA ? "AP+sta" : "off");
        }
        return true;
    }
    if (verb == "imu") {               /* the heading the fox sweep uses (imu.h) */
        if (!imu_ok()) { errf("imu: none found on the touch bus"); return true; }
        float g[3];
        imu_gravity(g);
        Serial.printf("IMU {\"addr\":%u,\"who\":%u,\"heading\":%.1f,\"rate\":%.1f,\"still\":%s,\"pitch\":%.1f,"
                      "\"g\":[%.2f,%.2f,%.2f]}\n", imu_addr(), imu_who(), imu_heading(), imu_rate(), imu_still() ? "true" : "false",
                      imu_pitch(), g[0], g[1], g[2]);
        return true;
    }
#if defined(RB_DOOM) && RB_DOOM
    if (verb == "doom") return doom_console(rest);   /* how fast it runs, the memory left (app_doom.cpp) */
    if (verb == "doomput") return doom_put_console(rest);   /* its game file over USB (doom_put.cpp) */
#endif
    if (verb == "hdg") {               /* which way the Recon points, for the app's map: HDG {...} (hdg.cpp) */
        if (!imu_ok()) { errf("hdg: no IMU on this board"); return true; }
        if (rest.length()) { errf("usage: hdg"); return true; }
        hdg_print();
        return true;
    }
    if (verb == "det") return det_verb(rest);
    if (verb == "flock") return flock_verb(rest);
#if !OUISPY_EXP_PRUNE_SERVICES
    if (verb == "fox") return fox_verb(rest);
    if (verb == "pcap") return cap_verb(0, rest);
    if (verb == "sniff") return cap_verb(1, rest);
    if (verb == "capfiles") { list_files(); return true; }
    if (verb == "capget") {
        String name, more, o, l;
        words(rest, name, more);
        words(more, o, l);
        if (!name.length()) { errf("usage: capget <name> [offset] [length]"); return true; }
        xfer_start(name.c_str(), (uint32_t)strtoul(o.c_str(), nullptr, 10), (uint32_t)strtoul(l.c_str(), nullptr, 10));
        return true;
    }
    if (verb == "logget") {                       /* a card log file, as capget sends one */
        String name, more, o, l;
        words(rest, name, more);
        words(more, o, l);
        if (!name.length()) { errf("usage: logget log/NNNN/<file> [offset] [length]"); return true; }
        if (!name.startsWith("log/")) name = String("log/") + name;
        xfer_start(name.c_str(), (uint32_t)strtoul(o.c_str(), nullptr, 10), (uint32_t)strtoul(l.c_str(), nullptr, 10));
        return true;
    }
    if (verb == "capstop") {
        if (s_x.on) xfer_end("stopped");
        Serial.println("OK capstop");
        return true;
    }
    if (verb == "capdel") {
        if (rest == "*") { del_all(); return true; }   /* every capture (del_all) */
        if (!safe_name(rest.c_str()) || rest.startsWith("ring:")) { errf("usage: capdel <name>|* (* deletes every capture)"); return true; }
        if (!map_sd_ready()) { errf("capdel: no card"); return true; }
        if (const char *why = card_busy(rest.c_str())) { errf("capdel %s: %s (stop it first)", rest.c_str(), why); return true; }
        xfer_drop(rest.c_str());
        int r = card_remove(rest.c_str());
        if (r == 0) Serial.println("OK capdel " + rest);
        else errf(r > 0 ? "capdel: no such file" : "capdel: the card would not remove it");
        return true;
    }
#else
    if (verb == "fox" || verb == "pcap" || verb == "sniff" || verb == "capfiles" ||
        verb == "capget" || verb == "logget" || verb == "capstop" || verb == "capdel") {
        errf("%s: not in this image", verb.c_str());
        return true;
    }
#endif
    return false;
}

/* ---------------------------------------------------------------- tick */
void modectl_tick(void)
{
#if !OUISPY_EXP_PRUNE_SERVICES
    /* a session that just stopped goes to the card */
    for (int w = 0; w < 2; ++w) {
        RbCapStatus st;
        if (!cap_status(w, &st)) continue;
        if (strcmp(st.state, s_lastState[w])) {
            bool stopped = !strcmp(st.state, "stopped") && *s_lastState[w];
            s_lastState[w] = st.state;
            if (stopped && cap_size(w, 0) && map_sd_ready()) save_start(w);
        }
    }
    save_step();
    xfer_step();
    del_step();
#endif
}

/* A verb line from the mesh (MESH_CMD_BLUECTL): the mode verbs that change
 * something, nothing that reads files or streams. 0 = done, 1 = refused or
 * failed (its ERR line is on this node's console), 2 = not a mesh verb. */
int modectl_remote(const char *line)
{
    String l(line);
    l.trim();
    String verb, rest;
    words(l, verb, rest);
#if !OUISPY_EXP_PRUNE_SERVICES
    if (verb != "fox" && verb != "det" && verb != "pcap" && verb != "sniff") return 2;
#else
    if (verb != "det") return 2;
#endif
    String a, b;
    words(rest, a, b);
    if (a == "" || a == "status" || a == "near" || a == "devices" || a == "presets" || (verb == "fox" && (a == "track" || a == "est")))
        return 2;                                 /* reads: local only (fox track's pages are for a phone or USB) */
    Serial.printf("[MESH] mode command from home: %s\n", l.c_str());
    s_err = false;
    modectl_console(verb, rest);
    return s_err ? 1 : 0;
}
