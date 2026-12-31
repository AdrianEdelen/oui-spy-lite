/**
 * sd_fmt.cpp - formatting the microSD card on the Recon (sd_fmt.h): the task that writes, what is in the slot, the
 * console. Where everything goes on a card, and the words, are sd_fmt_core.h's; the mount is map_tiles.cpp's, which
 * lets go of the card for this (map_sd_take) and mounts it again after.
 *
 * Written sector by sector through the SPI driver and not with FatFs's f_mkfs, which says nothing from its start to
 * its end (a minute and more for a big card), starts the partition wherever it falls and gives the card no name.
 */
#include "sd_fmt.h"

#include <time.h>

#include "driver/sdmmc_defs.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#include "map_tiles.h"
#include "ms_time.h"
#include "mode_ctl.h"
#include "rb_capture.h"
#include "sd_wake_core.h"
#include "shell.h"
#include "rb_out_redirect.h"   /* last: the console, USB and the phone's link */

#define STACK     4096
#define RUN_SEC   16           /* sectors a write, 8 KB: the bus is held some 8 ms for one, and free after it */
/* The longest the driver waits for the card after each 512 bytes, the bus held and the core going round in the wait:
 * 17 of them stay under 5 s, the task watchdog's. A card that needed longer once gets twice that from then on (an SDXC
 * card may take 500 ms), for half as many sectors a write. One busy for longer still has its time in up_again, with
 * the bus free and the core asleep. */
#define BUSY_MS   250
#define TRIES     6            /* a write that fails, in 3 s or so: then the card is given up */
#define BACK_SEC  2048u        /* a card that was away starts again 1 MB back: what it had not stored yet */
#define AWAY_MOST 20           /* and is given up when that keeps happening */
#define LOOK_MS   2000UL       /* between two looks at the slot while the page is open */
#define OPEN_MS   1500UL       /* the page asks twice a second */
#define SEEN_MS   120000UL     /* `sdfmt yes` means the card seen last, if that was not longer ago */

/* ------------------------------------------------------------- the task */
/* A look at the card in the slot, or a format of it; in PSRAM. The task has it until `over`, then the loop. */
typedef struct {
    bool fmt;
    uint32_t want;             /* format this card and no other; 0: the one that is in */
    uint32_t serial, when;
    sdspi_dev_handle_t dev;
    bool up;
    sdmmc_card_t card;
    uint32_t id, sectors;      /* the card found, 0: none */
    int on;                    /* SF_ON_* */
    uint32_t spc;
    uint32_t ms;
    volatile uint32_t t0, done, all;   /* clearing since, sectors cleared, of so many */
    uint32_t away;             /* times the card had to be brought up again */
    int err;                   /* SF_E_* ... */
    esp_err_t esp;             /* ... the driver's last word, and the sector it was about */
    uint32_t at;
    uint32_t stack;            /* the task's stack never used, in bytes */
    bool over;
    uint8_t sec[2 * SF_SEC];
    uint8_t zero[RUN_SEC * SF_SEC];
} Job;
static Job *J;                 /* the loop's: the one under way */

static bool over(void) { return __atomic_load_n(&J->over, __ATOMIC_ACQUIRE); }

/* The display is on the same bus: held for one command at a time. */
static esp_err_t busTx(int slot, sdmmc_command_t *c)
{
    c->arg = sd_spi_arg(c->opcode, c->arg);
    shell_spi_lock();
    const esp_err_t e = sdspi_host_do_transaction(slot, c);
    shell_spi_unlock();
    return e;
}
static esp_err_t busClk(int slot, uint32_t khz)
{
    shell_spi_lock();
    const esp_err_t e = sdspi_host_set_card_clk(slot, khz);
    shell_spi_unlock();
    return e;
}

/* Which card it is: its serial number and the rest of its identity, and its size. Never 0. */
static uint32_t card_id(const sdmmc_card_t *c)
{
    const int v[] = { c->cid.mfg_id, c->cid.oem_id, c->cid.revision, c->cid.serial, c->cid.date, c->csd.capacity };
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof v; i++) h = (h ^ ((const uint8_t *)v)[i]) * 16777619u;
    for (size_t i = 0; i < sizeof c->cid.name && c->cid.name[i]; i++) h = (h ^ (uint8_t)c->cid.name[i]) * 16777619u;
    return h ? h : 1;
}

static void bus_down(Job *j)
{
    if (!j->up) return;
    j->up = false;
    shell_spi_lock();
    sdspi_host_remove_device(j->dev);
    gpio_set_direction((gpio_num_t)PIN_SD_CS, GPIO_MODE_OUTPUT);   /* the card deselected, not left floating */
    gpio_set_level((gpio_num_t)PIN_SD_CS, 1);
    shell_spi_unlock();
}

/* A write that failed in the middle of its sectors leaves the card waiting for the rest of them, as a restart in one
 * does, and while it waits it may hear no command, not even the one to start over. So first the clocks that bring a
 * sector it was at to its end, then the byte that says there are no more (FD); to any other card that is nothing. On
 * the bare bus, its CS by hand: the driver has no call for it. */
static void end_run(void)
{
    spi_device_interface_config_t c = {};
    c.clock_speed_hz = 4 * 1000 * 1000;
    c.spics_io_num = -1;
    c.queue_size = 1;
    spi_device_handle_t d;
    shell_spi_lock();
    if (spi_bus_add_device(SPI2_HOST, &c, &d) == ESP_OK) {
        gpio_set_level((gpio_num_t)PIN_SD_CS, 1);
        gpio_set_direction((gpio_num_t)PIN_SD_CS, GPIO_MODE_OUTPUT);
        spi_device_acquire_bus(d, portMAX_DELAY);
        for (int i = 0; i < 36; i++) {
            alignas(4) uint8_t b[16];
            memset(b, 0xFF, sizeof b);
            if (i == 34) b[0] = 0xFD;                       /* after 544: a sector, its check and some */
            spi_transaction_t t = {};
            t.length = sizeof b * 8;
            t.tx_buffer = b;
            gpio_set_level((gpio_num_t)PIN_SD_CS, i == 35); /* (it lets go of its line on a clock after its CS) */
            spi_device_polling_transmit(d, &t);
        }
        spi_device_release_bus(d);
        spi_bus_remove_device(d);
    }
    shell_spi_unlock();
    vTaskDelay(pdMS_TO_TICKS(20));                          /* (it stores what it was given) */
}

/* The card found and spoken to: its identity and its size in j->card. */
static esp_err_t bus_up(Job *j)
{
    end_run();
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.max_freq_khz = 20000;
    host.do_transaction = busTx;
    host.set_card_clk = busClk;
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.host_id = SPI2_HOST;
    dev.gpio_cs = (gpio_num_t)PIN_SD_CS;
    shell_spi_lock();
    esp_err_t e = sdspi_host_init_device(&dev, &j->dev);
    shell_spi_unlock();
    if (e != ESP_OK) return e;
    j->up = true;
    host.slot = j->dev;
    e = sdmmc_card_init(&host, &j->card);
    if (e == ESP_OK && !j->card.is_mem) e = ESP_ERR_NOT_SUPPORTED;
    if (e != ESP_OK) bus_down(j);
    return e;
}

/* The driver's own sdmmc_write_sectors, with BUSY_MS in place of its waits and many sectors at once from PSRAM. */
static esp_err_t wr(Job *j, uint32_t lba, uint32_t n, const uint8_t *src)
{
    for (;;) {
        const uint32_t most = j->away ? RUN_SEC / 2 : RUN_SEC, k = n < most ? n : most;
        sdmmc_command_t c = {};
        c.opcode = k == 1 ? MMC_WRITE_BLOCK_SINGLE : MMC_WRITE_BLOCK_MULTIPLE;
        c.arg = (j->card.ocr & SD_OCR_SDHC_CAP) ? lba : lba * SF_SEC;
        c.flags = SCF_CMD_ADTC | SCF_RSP_R1;
        c.blklen = SF_SEC;
        c.data = (void *)src;
        c.datalen = k * SF_SEC;
        c.timeout_ms = j->away ? 2 * BUSY_MS : BUSY_MS;
        const esp_err_t e = busTx(j->card.host.slot, &c);
        if (e != ESP_OK || k == n) return e;
        lba += k;
        n -= k;
        src += k * SF_SEC;
        vTaskDelay(1);
    }
}

/* After a command that failed: the card given time (it may only have been busy with itself), then brought up again.
 * SF_E_OK: the same one is there. */
static int up_again(Job *j, int t)
{
    bus_down(j);
    vTaskDelay(pdMS_TO_TICKS(t ? 500 : 50));
    const esp_err_t e = bus_up(j);
    if (e != ESP_OK) return e == ESP_ERR_NO_MEM ? SF_E_MEMORY : SF_E_PULLED;
    if (card_id(&j->card) != j->id) return SF_E_OTHER;      /* nothing more is written to that one */
    j->away++;
    return SF_E_OK;
}

/* One read or write, until it is done or the card is given up (then why). */
static int io(Job *j, bool write, uint32_t lba, uint32_t n, uint8_t *buf)
{
    int why = SF_E_OK;
    for (int t = 0; t <= TRIES; t++) {
        if (t) {
            why = up_again(j, t - 1);
            if (why == SF_E_OTHER) return why;
            if (why != SF_E_OK) continue;
        }
        const esp_err_t e = write ? wr(j, lba, n, buf) : sdmmc_read_sectors(&j->card, buf, lba, n);
        if (e == ESP_OK) return SF_E_OK;
        j->esp = e;
        j->at = lba;
        /* (a write refused: every one by a card that is locked, some by one that is worn out) */
        why = e == ESP_ERR_NO_MEM ? SF_E_MEMORY : !write || e != ESP_FAIL ? SF_E_QUIET : j->all ? SF_E_WORN : SF_E_LOCKED;
    }
    return why;
}

/* What is on the card now, by its first sectors. */
static int sniff(Job *j)
{
    uint8_t *a = j->sec, *b = j->sec + SF_SEC;
    auto rd = [j](uint32_t lba, uint8_t *to) { return lba < j->sectors && sdmmc_read_sectors(&j->card, to, lba, 1) == ESP_OK; };
    if (!rd(0, a)) return SF_ON_OTHER;
    uint8_t type;
    uint32_t at = sf_mbr_part(a, &type);
    const int whole = sf_kind(a, NULL);                     /* no map at all, one file system from the first sector on */
    if (whole != SF_ON_OTHER && whole != SF_ON_NOTHING) return whole;
    if (type == 0xEE) at = rd(2, b) ? sf_gpt_part(b) : 0;   /* a GUID map: its list starts in the third sector */
    if (!at) return sf_kind(a, rd(2, b) ? b : NULL);
    if (!rd(at, a)) return SF_ON_OTHER;
    return sf_kind(a, rd(at + 2, b) ? b : NULL);
}

/* After the card was away: from how far before, and not for ever. */
static bool go_back(Job *j, uint32_t *done)
{
    *done -= *done < BACK_SEC ? *done : BACK_SEC;
    return j->away <= AWAY_MOST;
}

/* The two ends cleared from *done on, then the sectors with something in them. */
static int put_all(Job *j, const sf_layout_t *l, uint32_t *done)
{
    for (int i = 0, r; i < SF_PUTS;) {
        const uint32_t away = j->away;
        uint32_t at, n;
        if (*done < j->all) {
            at = sf_clear_at(l, *done, RUN_SEC, &n);
            if ((r = io(j, true, at, n, j->zero))) return r;
            *done += n;
        } else {
            sf_put(l, i, j->serial, j->when, &at, j->sec);
            if ((r = io(j, true, at, 1, j->sec))) return r;
            i++;
        }
        if (j->away != away) {
            if (!go_back(j, done)) return SF_E_QUIET;
            i = 0;
        }
        j->done = *done;
        vTaskDelay(1);                                      /* the display, the loop's other work, the idle task */
    }
    return SF_E_OK;
}

/* Kept? All of those, and some of the cleared ones. */
static int kept(Job *j, const sf_layout_t *l)
{
    uint8_t *back = j->sec + SF_SEC;
    uint32_t at;
    int r;
    for (int i = 0; i < SF_PUTS; i++) {
        sf_put(l, i, j->serial, j->when, &at, j->sec);
        if ((r = io(j, false, at, 1, back))) return r;
        j->at = at;
        if (memcmp(j->sec, back, SF_SEC)) return SF_E_WORN;
    }
    for (uint32_t i = 1; i < 32; i++) {
        at = l->fat1 + 1 + (uint32_t)((uint64_t)(l->data - l->fat1 - 2) * i / 32);
        if (at == l->fat1 + l->fat) at++;                   /* the second table's head is not empty */
        if ((r = io(j, false, at, 1, back))) return r;
        j->at = at;
        if (memcmp(back, j->zero, SF_SEC)) return SF_E_WORN;
    }
    return SF_E_OK;
}

static int format(Job *j)
{
    sf_layout_t l;
    int r = sf_layout(j->sectors, &l);
    if (r) return r;
    j->spc = l.spc;
    /* One sector first, read back at once: a card that takes no writes is found out with nothing else touched. The
     * old map goes with it, so whatever happens from here on no one opens a card half cleared. */
    for (int i = 0; i < SF_SEC; i += 4) sf_u32(j->sec, i, j->serial);
    if ((r = io(j, true, 0, 1, j->sec))) return r;
    if ((r = io(j, false, 0, 1, j->sec + SF_SEC))) return r;
    if (memcmp(j->sec, j->sec + SF_SEC, SF_SEC)) return SF_E_LOCKED;

    uint32_t done = 0;
    j->t0 = millis();
    j->all = sf_clear(&l);
    for (;;) {
        if ((r = put_all(j, &l, &done))) return r;
        const uint32_t away = j->away;
        r = kept(j, &l);
        if (j->away == away) break;
        if (!go_back(j, &done)) return SF_E_QUIET;          /* (pulled while read back: written again, then asked again) */
    }
    if (!r) j->on = SF_ON_FAT32;
    return r;
}

static int work(Job *j)
{
    esp_err_t e = bus_up(j);
    /* (an empty slot is silent; a card just put in may have heard the display's bytes and answer in a mess, once) */
    for (int t = 0; e != ESP_OK && (j->fmt || e != ESP_ERR_TIMEOUT) && t < 2; t++) {
        vTaskDelay(pdMS_TO_TICKS(200));
        e = bus_up(j);
    }
    j->esp = e;
    if (e != ESP_OK) return e == ESP_ERR_NO_MEM ? SF_E_MEMORY : SF_E_NONE;
    j->id = card_id(&j->card);
    j->sectors = (uint32_t)j->card.csd.capacity;
    if (j->fmt && (!j->want || j->want == j->id)) return format(j);
    j->on = sniff(j);
    return j->fmt ? SF_E_OTHER : SF_E_OK;
}

static void task(void *arg)
{
    Job *j = (Job *)arg;
    j->err = work(j);
    j->ms = j->t0 ? millis() - j->t0 : 0;
    if (j->err == SF_E_QUIET || j->err == SF_E_WORN) up_again(j, 1);   /* (the mount is next: it finds the card idle) */
    bus_down(j);
    j->stack = uxTaskGetStackHighWaterMark(NULL);
    __atomic_store_n(&j->over, true, __ATOMIC_RELEASE);     /* the loop's from here on */
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------- the loop */
static sdfmt_info_t S = { false, false, 0, 0, false, false, 0, 0, "", false, 0, 0, -1, 0 };   /* (none formatted yet: -1) */
static uint32_t s_seenMs;      /* when S was last true of the slot */
static uint32_t s_watchMs, s_slotMs, s_lookMs;
static uint32_t s_tried;       /* the card found in the slot that a mount was tried for */
static bool s_next;            /* FORMAT asked for while the slot is being looked at: right after, this card */
static uint32_t s_nextWant;

/* Someone else's files on the card: it is not touched (nothing of theirs is lost by waiting). */
static const char *busy_why(bool line)
{
    if (rb_cap_on()) return line ? "a capture is being recorded (cap off, then again)" : "CAPTURE RUNNING";
    if (modectl_card_busy()) return line ? "a capture is being saved, sent or deleted" : "FILES IN USE";
    if (map_dl_active()) return line ? "map tiles are being downloaded (mapdl stop, then again)" : "MAPS DOWNLOADING";
    return "";
}

static bool start(bool fmt, uint32_t want)
{
    Job *j = (Job *)heap_caps_calloc(1, sizeof(Job), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!j) return false;
    j->fmt = fmt;
    j->want = want;
    j->serial = esp_random();
    const time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    j->when = t < 1600000000 ? sf_when(0, 0, 0, 0, 0, 0)
                             : sf_when(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    map_sd_take(fmt ? "FORMAT 0%" : NULL);
    /* (internal RAM is the radios' too: asked for after the mount has given its own back. On the loop's core, taking
     * turns with it: the bus's interrupt is there, and from the other core IDF's lock of the bus can lose a hand-over,
     * with everybody waiting for good: map_sd_start) */
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < STACK + 2048 ||
        xTaskCreatePinnedToCore(task, "sdfmt", STACK, j, 1, NULL, 1) != pdPASS) {
        heap_caps_free(j);
        map_sd_give(fmt);
        if (fmt) map_sd_ready();                            /* nothing was touched: all as it was */
        return false;
    }
    J = j;
    return true;
}

/* What was seen of the slot is of no use any more: what is in is not known until the next look. */
static void forget(void) { S.known = S.in = S.mounted = false; }

static void seen_mounted(void)
{
    const sdmmc_card_t *c = (const sdmmc_card_t *)map_sd_card();
    if (!c) return;
    int fat = 32;
    S.known = S.in = S.mounted = true;
    S.id = card_id(c);
    S.bytes = (uint64_t)(uint32_t)c->csd.capacity * SF_SEC;
    S.usedKnown = map_sd_used(&S.used, &fat);
    S.on = fat == 32 ? SF_ON_FAT32 : SF_ON_FAT;
    s_seenMs = millis();
}

static void mount_again(void)
{
    map_sd_remount();
    if (map_sd_ready()) seen_mounted();
}

/* What a job found in the slot. */
static void seen(const Job *j)
{
    S.known = true;
    S.mounted = false;
    S.in = j->id != 0;
    S.id = j->id;
    S.bytes = (uint64_t)j->sectors * SF_SEC;
    S.on = j->on;
    s_seenMs = millis();
}

static void look_end(const Job *j)
{
    map_sd_give(false);
    seen(j);
    if (!S.in) {
        s_tried = 0;
        if (map_sd_in()) mount_again();                     /* the one that was not FAT32 is out */
        return;
    }
    /* Put in since the Recon last looked: mounted, as at power-up. One try for a card. */
    const bool fat = S.on == SF_ON_FAT32 || S.on == SF_ON_FAT;
    if (S.id == s_tried || (map_sd_in() && !fat)) return;
    s_tried = S.id;
    mount_again();
}

/* Once the card is the Recon's again: the result said, on the console and on whatever screen is shown. */
static void format_end(const Job *j)
{
    char sz[16];
    seen(j);
    sf_size_text(sz, sizeof sz, S.bytes);
    map_sd_give(true);
    const bool ok = map_sd_ready();                         /* mounted in this pass, as `log mount` does */
    const int err = j->err == SF_E_OK && !ok ? SF_E_MOUNT : j->err;
    S.last = err;
    S.last_s = (j->ms + 999) / 1000;
    s_tried = j->id;
    if (ok) seen_mounted();
    else {                                                  /* pulled out, another one, half done: looked at afresh */
        forget();
        s_lookMs = millis() - LOOK_MS;
    }
    if (err == SF_E_OK) {
        modectl_card_new();
        Serial.printf("SDFMT {\"state\":\"done\",\"card\":\"%s\",\"s\":%lu.%lu}\n", sz, (unsigned long)(j->ms / 1000),
                      (unsigned long)(j->ms % 1000 / 100));
        Serial.printf("OK sdfmt: the %s card is FAT32 now, called RECON, and in use (%lu.%lu s, %lu byte clusters, "
                      "brought up again %lu times, %lu bytes of the task's stack left)\n", sz, (unsigned long)(j->ms / 1000),
                      (unsigned long)(j->ms % 1000 / 100), (unsigned long)j->spc * SF_SEC, (unsigned long)j->away,
                      (unsigned long)j->stack);
        shell_toast("CARD FORMATTED", C_ACCENT, 3000);
        return;
    }
    char t[48];
    Serial.printf("SDFMT {\"state\":\"failed\",\"why\":\"%s\"}\n", sf_why(err));
    Serial.printf("ERR sdfmt: %s (%s, sector %lu, %lu bytes of the task's stack left)\n", sf_why_line(err),
                  esp_err_to_name(j->esp), (unsigned long)j->at, (unsigned long)j->stack);
    snprintf(t, sizeof t, "FORMAT FAILED: %s", sf_why(err));
    shell_toast(t, C_RED, 4000);
}

/* A format begun; or the reason, on the console, and on the screen when it is no one's doing. */
static bool format_begin(uint32_t want)
{
    const char *busy = busy_why(true);
    if (busy[0]) {
        Serial.printf("ERR sdfmt: not now: %s\n", busy);
        return false;
    }
    S.pct = 0;
    S.left_s = 0;
    if (start(true, want)) return true;
    S.last = SF_E_MEMORY;
    S.last_s = 0;
    Serial.printf("ERR sdfmt: %s\n", sf_why_line(SF_E_MEMORY));
    shell_toast("FORMAT FAILED: NO MEMORY FREE", C_RED, 4000);
    return false;
}

static void job_end(void)
{
    Job *j = J;
    J = NULL;
    if (j->fmt) format_end(j);
    else if (!s_next) look_end(j);
    else {                                                  /* (not mounted first, only to be let go of again) */
        s_next = false;
        map_sd_give(false);
        seen(j);
        format_begin(s_nextWant);
    }
    heap_caps_free(j);
}

/* A look at the slot: a mounted card asked whether it is still there, else one looked for by the task. */
static void look(void)
{
    s_lookMs = millis();
    if (busy_why(false)[0]) {                               /* (it is there, and in use) */
        if (map_sd_in() == 2) seen_mounted();
        return;
    }
    if (map_sd_ready()) {
        sdmmc_card_t *c = (sdmmc_card_t *)map_sd_card();
        shell_spi_lock();
        const bool there = c && sdmmc_get_status(c) == ESP_OK;
        shell_spi_unlock();
        if (there) {
            seen_mounted();
            return;
        }
        mount_again();                                      /* pulled out: what is in the slot now */
        if (map_sd_in() == 2) return;
    }
    if (!start(false, 0)) forget();
}

/* The look under way finished (a tenth of a second): for a console line that needs its answer. */
static void look_wait(void)
{
    for (const uint32_t t = millis(); J && !J->fmt && millis() - t < 3000;) {
        if (over()) job_end();
        else delay(2);
    }
}

static void progress(uint32_t now)
{
    static uint32_t s_sayMs;
    const uint32_t done = J->done, all = J->all;
    S.left_s = all ? sf_left_s(done, all, now - J->t0) : 0;
    const unsigned pct = sf_pct(done, all);
    if (pct != S.pct) {
        char t[16];
        S.pct = pct;
        snprintf(t, sizeof t, "FORMAT %u%%", pct);
        map_sd_take(t);                                     /* (its words wherever the card's state is shown) */
    }
    if (now - s_sayMs < 1000) return;
    s_sayMs = now;
    Serial.printf("SDFMT {\"state\":\"formatting\",\"pct\":%u,\"left_s\":%lu}\n", pct, (unsigned long)S.left_s);
}

/* A page that asks for looks at the slot was drawn just now. */
static bool on_screen(uint32_t at) { return at && millis() - at < OPEN_MS; }

void sdfmt_tick(void)
{
    const uint32_t now = millis();
    if (J) {
        if (over()) job_end();
        else if (J->fmt) progress(now);
        return;
    }
    if ((on_screen(s_watchMs) || on_screen(s_slotMs)) && now - s_lookMs >= LOOK_MS) look();
}

static void watch(uint32_t *at)
{
    if (!on_screen(s_watchMs) && !on_screen(s_slotMs) && !J) {   /* just opened: what was seen last may be long gone */
        forget();
        if (map_sd_in() == 2) seen_mounted();
        s_lookMs = millis() - LOOK_MS;
    }
    *at = ms_stamp(millis());
}

bool sdfmt_open(void) { return on_screen(s_watchMs); }
void sdfmt_watch(void) { watch(&s_watchMs); }
void sdfmt_slot(void) { watch(&s_slotMs); }
const char *sdfmt_busy(bool line) { return s_next || (J && J->fmt) ? line ? "the card is being formatted" : "FORMATTING" : busy_why(line); }

void sdfmt_info(sdfmt_info_t *o)
{
    *o = S;
    o->running = s_next || (J && J->fmt);
    o->busy = o->running ? "" : busy_why(false);
}

/* --------------------------------------------------------------- console */
/* SDFMT {"state":"card","card":"64 GB","bytes":...,"on":"EXFAT","mounted":false,...} */
static void say(void)
{
    sdfmt_info_t i;
    sdfmt_info(&i);
    char b[320], sz[16];
    int n = snprintf(b, sizeof b, "SDFMT {\"state\":\"%s\"",
                     i.running ? "formatting" : i.in ? "card" : i.known ? "none" : "unknown");
    if (i.running) n += snprintf(b + n, sizeof b - n, ",\"pct\":%u,\"left_s\":%lu", i.pct, (unsigned long)i.left_s);
    if (i.in) {
        sf_size_text(sz, sizeof sz, i.bytes);
        n += snprintf(b + n, sizeof b - n, ",\"card\":\"%s\",\"bytes\":%llu", sz, (unsigned long long)i.bytes);
    }
    if (i.in && !i.running) {
        n += snprintf(b + n, sizeof b - n, ",\"on\":\"%s\",\"mounted\":%s", sf_on_word(i.on), i.mounted ? "true" : "false");
        if (i.mounted && i.usedKnown) n += snprintf(b + n, sizeof b - n, ",\"used\":%llu", (unsigned long long)i.used);
    }
    if (i.busy[0]) n += snprintf(b + n, sizeof b - n, ",\"busy\":\"%s\"", i.busy);
    if (i.last >= 0) snprintf(b + n, sizeof b - n, ",\"last\":\"%s\",\"last_s\":%lu", sf_why(i.last), (unsigned long)i.last_s);
    Serial.printf("%s}\n", b);
}

bool sdfmt_console(const String &verb, const String &rest)
{
    if (verb != "sdfmt") return false;
    const bool yes = rest == "yes";
    if (rest.length() && !yes) {
        Serial.println("ERR usage: sdfmt (what card is in) | sdfmt yes (formats it: everything on it goes)");
        return true;
    }
    /* This card and no other: the one the page shows, else the one seen last or the one in use. */
    const uint32_t shown = sdfmt_open() && S.known && S.in ? S.id : 0;
    if (!yes) {
        char sz[16];
        if (!J) look();
        look_wait();
        if (J && !J->fmt) {
            Serial.println("ERR sdfmt: the card takes its time to answer (again in a moment)");
            return true;
        }
        const char *busy = J ? "" : busy_why(true);
        say();
        sf_size_text(sz, sizeof sz, S.bytes);
        if (J) Serial.printf("OK sdfmt: formatting, %u%%\n", S.pct);
        else if (busy[0]) Serial.printf("ERR sdfmt: not now: %s\n", busy);
        else if (!S.known) Serial.printf("ERR sdfmt: %s\n", sf_why_line(SF_E_MEMORY));
        else if (!S.in) Serial.printf("ERR sdfmt: %s\n", sf_why_line(SF_E_NONE));
        else if (S.mounted) Serial.printf("OK sdfmt: %s card in, %s, in use; sdfmt yes erases everything on it\n", sz, sf_on_word(S.on));
        else Serial.printf("OK sdfmt: %s card in, %s on it; sdfmt yes makes it FAT32 and erases everything on it\n", sz, sf_on_word(S.on));
        return true;
    }
    if (s_next || (J && J->fmt)) {
        Serial.printf("ERR sdfmt: formatting already, %u%%\n", S.pct);
        return true;
    }
    if (map_sd_in() == 2) seen_mounted();
    const uint32_t want = shown ? shown : S.known && S.in && millis() - s_seenMs < SEEN_MS ? S.id : 0;
    if (J) {                                                /* the loop does not wait for the look's tenth of a second */
        s_next = true;
        s_nextWant = want;
        S.pct = 0;
        S.left_s = 0;
    } else if (!format_begin(want)) return true;
    say();                                                  /* (the result's lines come when it is done) */
    return true;
}
