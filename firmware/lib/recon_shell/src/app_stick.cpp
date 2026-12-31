/**
 * app_stick.cpp - the app stick (app_stick.h): the port between its two controllers, the app file on the card, the
 * stick, the console. What is on the stick, when it is over and the words for it are app_stick_core.h's; the screens are
 * app_stick_page.cpp's.
 *
 * It is a start of its own and not a thing of the running shell: USB-OTG takes the pins from the console, the card is
 * read as fast as it goes, and the radios, the modes and the C5 have no part in it. So START restarts the Recon with a
 * word left in RTC memory, setup comes here instead of to the shell, and any end of it is a restart again.
 */
#include "app_stick.h"

#if RB_APP_STICK

#include "driver/periph_ctrl.h"
#include "esp32-hal-tinyusb.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include "soc/rtc_cntl_struct.h"
#include "soc/usb_serial_jtag_struct.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "ff.h"

#include "app_stick_core.h"
#include "car_mode.h"
#include "map_tiles.h"
#include "sd_fmt.h"
#include "shell.h"
#include "rb_out_redirect.h"   /* last: the console, USB and the phone's link */

#define ASKED     0x0A551C4Bu
#define PIECES    2048         /* runs of the file on the card: 24 KB of PSRAM, while it is a stick */
#define WAIT_MS   250          /* USB waits so long at most for the card, then asks again */
#define RUN_SEC   16           /* sectors at once ... */
#define CARD_MS   200          /* ... and how long the card may take over each (its rules give it 100 to read one) */
#define DOG_S     10

/* --------------------------------------------------------------- the port */
/* The S3 has one pair of USB pins and two controllers for them: USB Serial/JTAG, which is the console and the way the
 * Recon is flashed, and USB-OTG, which can be a stick. A restart does not change which of them has the pins (a bit of
 * the RTC's, RTC_CNTL_USB_CONF_REG: only the power's going clears it), so a start finds them as the last one left them. */
RTC_NOINIT_ATTR static uint32_t s_ask[2];

/* The pins to USB Serial/JTAG, as they are at power-up (hal/usb_phy_ll.h usb_phy_ll_int_jtag_enable, whose header is
 * not C++), with nothing on the line for a moment before: the host is to see the stick go. */
static void port_home(void)
{
    periph_module_reset(PERIPH_USB_MODULE);
    car_usb_line(false);
    USB_SERIAL_JTAG.conf0.phy_sel = 0;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
    RTCCNTL.usb_conf.sw_hw_usb_phy_sel = 1;
    RTCCNTL.usb_conf.sw_usb_phy_sel = 0;
    delay(50);
    car_usb_line(true);
}

bool app_stick_boot(void)
{
    const bool asked = s_ask[0] == ASKED && s_ask[1] == ~ASKED && esp_reset_reason() == ESP_RST_SW;
    s_ask[0] = s_ask[1] = 0;               /* once: what ends the stick, a crash too, ends in the Recon */
    if ((RTCCNTL.usb_conf.sw_hw_usb_phy_sel && RTCCNTL.usb_conf.sw_usb_phy_sel) || USB_SERIAL_JTAG.conf0.pad_pull_override)
        port_home();
    return asked;
}

/* ------------------------------------------------------ the file on the card */
typedef struct {
    char name[256], path[272];             /* FatFs's: with the card's number before it */
    uint32_t size, when;
} app_file_t;

/* The app's file: in the card's root or its folder "app", the one as_better picks. AS_PLUG: there it is; else why not.
 * The mounted card is asked through FatFs (a name, a size and a date in one go). */
static int find_app(app_file_t *f)
{
    f->path[0] = 0;
    sdmmc_card_t *const card = (sdmmc_card_t *)map_sd_card();
    const BYTE pd = card ? ff_diskio_get_pdrv_card(card) : 0xFF;
    if (pd == 0xFF) return map_sd_in() == 1 ? AS_NOFAT : AS_NOCARD;
    struct look_t { FF_DIR d; FILINFO i; };
    look_t *l = (look_t *)heap_caps_malloc(sizeof *l, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!l) return AS_CARDBAD;
    bool read = false;
    for (const char *dir : { "/", "/app/" }) {
        char at[12];
        snprintf(at, sizeof at, "%u:%.4s", (unsigned)pd, dir);
        shell_spi_lock();
        if (f_opendir(&l->d, at) == FR_OK) {
            read = true;
            while (f_readdir(&l->d, &l->i) == FR_OK && l->i.fname[0]) {
                const uint32_t when = (uint32_t)l->i.fdate << 16 | l->i.ftime;
                if ((l->i.fattrib & AM_DIR) || !l->i.fsize || l->i.fsize > AS_MOST || !as_named(l->i.fname)) continue;
                if (f->path[0] && !as_better(l->i.fname, when, f->name, f->when)) continue;
                strlcpy(f->name, l->i.fname, sizeof f->name);
                snprintf(f->path, sizeof f->path, "%u:%s%s", (unsigned)pd, dir, l->i.fname);
                f->size = (uint32_t)l->i.fsize;
                f->when = when;
            }
            f_closedir(&l->d);
        }
        shell_spi_unlock();
    }
    free(l);
    return f->path[0] ? AS_PLUG : read ? AS_NOAPP : AS_CARDBAD;
}

/* -------------------------------------------------------------- the stick */
typedef struct {
    app_file_t file;
    as_vol_t v;
    as_ahead_t a;                          /* USB's task and the card's, under s_mux */
    as_gone_t gone;                        /* USB's task alone; the loop reads how many */
    sdmmc_card_t *card;
    int n;
    as_run_t run[PIECES];
} stick_t;
static stick_t *S;                         /* PSRAM, made when it is a stick: the Recon has none of it */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_got;            /* the card's task: a piece has come, or not */
static TaskHandle_t s_reader;
static volatile bool s_stop, s_stopped;
static volatile bool s_out, s_bad;         /* told to go; the card did not give what was asked for last */
static bool s_past;                        /* USB's task alone: what was asked for last is after the stick's end */
static volatile uint32_t s_lastMs;         /* when some of the file was asked for last, and answered */

/* While the driver waits for the card it holds the bus, the panel's too, and the core goes round in it: so a little at a
 * time, and after a wait the loop has its turn (the buttons, the screen, the watchdog). */
static bool sectors(void *, uint32_t lba, uint32_t n, uint8_t *to)
{
    for (uint32_t k; n; n -= k, lba += k, to += k * AS_SEC) {
        k = n < RUN_SEC ? n : RUN_SEC;
        bool ok = false;
        for (int i = 0; i < 3 && !ok && !s_stop; i++) {
            const uint32_t t0 = millis();
            shell_spi_lock();
            ok = sdmmc_read_sectors(S->card, to, lba, k) == ESP_OK;
            shell_spi_unlock();
            if (!ok || millis() - t0 >= CARD_MS) delay(20);
        }
        if (!ok) return false;
    }
    return true;
}

/* The file's sectors [at, at + n), to RAM the bus can write to itself. */
static bool file_read(uint32_t at, uint32_t n, uint8_t *to)
{
    uint32_t i = 0;
    while (i < n) {
        uint32_t k;
        const uint32_t lba = as_where(S->run, S->n, at + i, &k);
        if (k > n - i) k = n - i;
        if (!sectors(nullptr, lba, k, to + i * AS_SEC)) return false;
        i += k;
    }
    as_clean(S->v.size, at, n, to);
    return true;
}

/* The file found, where its pieces lie and that it is whole. b: a piece's room (AS_AHEAD sectors). */
static int open_app(uint8_t *b)
{
    const int st = find_app(&S->file);
    if (st != AS_PLUG) return st;
    if (!as_vol(&S->v, S->file.size, S->file.when)) return AS_NOAPP;
    S->card = (sdmmc_card_t *)map_sd_card();
    FIL *f = (FIL *)heap_caps_malloc(sizeof(FIL), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!f) return AS_CARDBAD;
    as_card_t c = {};
    uint32_t first = 0;
    shell_spi_lock();
    if (f_open(f, S->file.path, FA_READ) == FR_OK) {
        const FATFS *v = f->obj.fs;
        if ((v->fs_type == FS_FAT16 || v->fs_type == FS_FAT32) && v->ssize == AS_SEC && S->card->csd.sector_size == AS_SEC) {
            c = { v->fs_type == FS_FAT32, v->csize, (uint32_t)v->database, (uint32_t)v->fatbase, v->fsize, v->n_fatent };
            first = f->obj.sclust;
        }
        f_close(f);
    }
    shell_spi_unlock();
    free(f);
    if (!first) return AS_CARDBAD;
    S->n = as_runs(&c, first, S->v.size, sectors, nullptr, b, AS_AHEAD, S->run, PIECES);
    if (S->n <= 0) return S->n == AS_R_PIECES ? AS_PIECES : S->n == AS_R_BROKEN ? AS_TORN : AS_CARDBAD;
    /* its first bytes and its last 22, which can lie across two sectors */
    const uint32_t secs = as_secs(S->v.size), last = secs < 2 ? 0 : secs - 2;
    uint8_t head[4];
    if (!file_read(0, 1, b)) return AS_CARDBAD;
    memcpy(head, b, sizeof head);
    if (S->v.size < 64) return AS_TORN;
    if (!file_read(last, secs - last, b)) return AS_CARDBAD;
    return as_whole(head, b + (S->v.size - last * AS_SEC) - 22) ? AS_PLUG : AS_TORN;
}

/* The card's task: the next piece, and the next. On the loop's core, as all that uses the card's bus (map_sd_start). */
static void reader(void *)
{
    while (!s_stop) {
        uint32_t n = 0, at = 0;
        uint8_t *to = nullptr;
        portENTER_CRITICAL(&s_mux);
        const int k = as_work(&S->a, &n);
        if (k >= 0) {
            at = S->a.s[k].busyAt;
            to = S->a.s[k].buf;
        }
        portEXIT_CRITICAL(&s_mux);
        if (k < 0) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
            continue;
        }
        const bool ok = file_read(at, n, to);
        portENTER_CRITICAL(&s_mux);
        as_done(&S->a, k, ok);
        portEXIT_CRITICAL(&s_mux);
        xSemaphoreGive(s_got);
    }
    s_stopped = true;
    vTaskDelete(nullptr);
}

/* What the radio asks of the stick, on USB's own task (the core's "usbd", the highest there is): it only copies, and
 * where the card is behind it sleeps until a piece has come, so that the card's task has the core. */
uint8_t tud_msc_get_maxlun_cb(void) { return 0; }
void tud_msc_inquiry_cb(uint8_t, uint8_t vendor[8], uint8_t product[16], uint8_t rev[4])
{
    memcpy(vendor, "OUI SPY ", 8);
    memcpy(product, "APP STICK       ", 16);
    memcpy(rev, "1.0 ", 4);
}
bool tud_msc_test_unit_ready_cb(uint8_t lun)
{
    if (s_out) tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3A, 0);   /* (told to go: no medium) */
    return !s_out;
}
/* Why the last one failed: TinyUSB says of every read that the stick is not there. It is, it does not read. */
int32_t tud_msc_request_sense_cb(uint8_t, void *buf, uint16_t)
{
    scsi_sense_fixed_resp_t *const r = (scsi_sense_fixed_resp_t *)buf;
    if (s_past && !s_out) {
        r->sense_key = SCSI_SENSE_ILLEGAL_REQUEST;
        r->add_sense_code = 0x21;
        r->add_sense_qualifier = 0;
    } else if (s_bad && !s_out) {
        r->sense_key = SCSI_SENSE_MEDIUM_ERROR;
        r->add_sense_code = 0x11;
        r->add_sense_qualifier = 0;
    }
    return sizeof *r;
}
void tud_msc_capacity_cb(uint8_t, uint32_t *count, uint16_t *size)
{
    *count = s_out ? 0 : S->v.sectors;
    *size = AS_SEC;
}
bool tud_msc_start_stop_cb(uint8_t, uint8_t, bool start, bool eject)
{
    if (eject) s_out = !start;
    return true;
}
bool tud_msc_is_writable_cb(uint8_t) { return false; }
int32_t tud_msc_write10_cb(uint8_t, uint32_t, uint32_t, uint8_t *, uint32_t) { return -1; }
int32_t tud_msc_scsi_cb(uint8_t lun, uint8_t const cmd[16], void *, uint16_t)
{
    if (cmd[0] == SCSI_CMD_PREVENT_ALLOW_MEDIUM_REMOVAL) return 0;
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0);
    return -1;
}

int32_t tud_msc_read10_cb(uint8_t, uint32_t lba, uint32_t offset, void *buf, uint32_t size)
{
    uint32_t n = size / AS_SEC;
    s_past = lba >= S->v.sectors;
    if (offset || !n || s_past) return -1; /* (its room is 8 sectors: the first two never) */
    if (n > S->v.sectors - lba) n = S->v.sectors - lba;
    uint8_t *const b = (uint8_t *)buf;
    const uint32_t at = as_of_file(&S->v, lba);
    if (at == AS_NONE) {
        uint32_t i = 0;
        do as_made(&S->v, lba + i, b + i * AS_SEC);
        while (++i < n && as_of_file(&S->v, lba + i) == AS_NONE);
        return (int32_t)(i * AS_SEC);
    }
    const uint32_t t0 = millis();
    for (;;) {
        const uint8_t *from = nullptr;
        uint32_t have = 0;
        portENTER_CRITICAL(&s_mux);
        const int t = as_take(&S->a, at, &from, &have);
        portEXIT_CRITICAL(&s_mux);
        if (t == AS_T_HAVE) {
            if (have > n) have = n;
            memcpy(b, from, have * AS_SEC);                      /* (a piece stays until as_used lets it go) */
            portENTER_CRITICAL(&s_mux);
            const bool more = as_used(&S->a, at, have);
            portEXIT_CRITICAL(&s_mux);
            if (more) xTaskNotifyGive(s_reader);
            as_went(&S->gone, at, have);
            s_bad = false;
            s_lastMs = millis();
            return (int32_t)(have * AS_SEC);
        }
        xTaskNotifyGive(s_reader);
        if (t == AS_T_BAD) {
            s_bad = true;
            s_lastMs = millis();
            return -1;
        }
        if (millis() - t0 >= WAIT_MS) return 0;                  /* not yet: asked again at once */
        xSemaphoreTake(s_got, pdMS_TO_TICKS(20));
    }
}

/* The USB classes a stick has not got, and TinyUSB's table names all the same (its usbd.c). Named here the core's own stay
 * out: 6 KB of buffers in internal RAM, and by way of one of them the core's USB object, which starts a task at every
 * start of the Recon. */
#define NOT_OURS(c)                                                                                  \
    void c##_init(void) {}                                                                           \
    void c##_reset(uint8_t) {}                                                                       \
    uint16_t c##_open(uint8_t, tusb_desc_interface_t const *, uint16_t) { return 0; }                \
    bool c##_control_xfer_cb(uint8_t, uint8_t, tusb_control_request_t const *) { return false; }     \
    bool c##_xfer_cb(uint8_t, uint8_t, xfer_result_t, uint32_t) { return false; }
extern "C" {
NOT_OURS(cdcd)
NOT_OURS(hidd)
NOT_OURS(midid)
NOT_OURS(videod)
NOT_OURS(vendord)
NOT_OURS(dfu_moded)
NOT_OURS(dfu_rtd)
}

static uint16_t storage(uint8_t *dst, uint8_t *itf)
{
    const uint8_t ep = tinyusb_get_free_duplex_endpoint();
    if (!ep) return 0;
    const uint8_t d[TUD_MSC_DESC_LEN] = { TUD_MSC_DESCRIPTOR(*itf, 0, ep, (uint8_t)(0x80 | ep), 64) };
    *itf += 1;
    memcpy(dst, d, sizeof d);
    return sizeof d;
}

/* The Recon off the line as a console, on it as a stick. Seeed's numbers for this board, not Espressif's: the app opens
 * for those (its usb_device_filter), and this is not the Recon to it. */
static bool usb_up(void)
{
    static char serial[17];                /* another file: another stick to the radio, nothing of this Recon's in it */
    snprintf(serial, sizeof serial, "%08lX%08lX", (unsigned long)S->v.serial, (unsigned long)S->v.size);
    if (tinyusb_enable_interface(USB_INTERFACE_MSC, TUD_MSC_DESC_LEN, storage) != ESP_OK) return false;
    tinyusb_device_config_t c = {};
    c.vid = 0x2886;
    c.pid = 0x0056;
    c.product_name = "OUI SPY app";
    c.manufacturer_name = "OUI SPY";
    c.serial_number = serial;
    c.fw_version = 0x0100;
    c.usb_version = 0x0200;                /* class 0: the interface's, storage and nothing else */
    c.usb_power_ma = 500;                  /* as the console says */
    c.webusb_url = "";
    return tinyusb_init(&c) == ESP_OK;
}

/* ------------------------------------------------------- the stick's own start */
/* The card is in: the file on it, and the Recon a stick with it. AS_PLUG: it is; else why not, the port the console's. */
static int stick_up(void)
{
    uint8_t *b[2];
    for (auto &p : b) p = (uint8_t *)heap_caps_malloc(AS_AHEAD * AS_SEC, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    S = (stick_t *)heap_caps_calloc(1, sizeof *S, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_got = xSemaphoreCreateBinary();
    if (!S || !b[0] || !b[1] || !s_got) return AS_NOUSB;
    if (sdmmc_card_t *c = (sdmmc_card_t *)map_sd_card()) c->host.command_timeout_ms = CARD_MS;
    const int st = open_app(b[0]);
    if (st != AS_PLUG) return st;
    as_ahead(&S->a, S->v.size, b[0], b[1]);
    as_gone(&S->gone, S->v.size);
    if (xTaskCreatePinnedToCore(reader, "stick", 4096, nullptr, 5, &s_reader, 1) != pdPASS) return AS_NOUSB;
    car_usb_line(false);                   /* the console unplugged, long enough for any host to see it */
    delay(200);
    if (usb_up()) return AS_PLUG;
    port_home();
    return AS_NOUSB;
}

/* A button let go of after it was seen up: the one held through the restart is none. */
static bool pressed(void)
{
    static uint8_t is[2] = { 0, 0 };       /* 0 not seen up yet, 1 up, 2 down */
    static const uint8_t k_pin[2] = { PIN_BTN_A, PIN_BTN_B };
    for (int i = 0; i < 2; i++) {
        const bool down = digitalRead(k_pin[i]) == LOW;
        if (is[i] == 2 && !down) return true;
        if (is[i] == 1 && down) is[i] = 2;
        if (is[i] == 0 && !down) is[i] = 1;
    }
    return false;
}

void app_stick_run(void)
{
    /* Whatever hangs from here on: a restart, and app_stick_boot gives the port back. */
    esp_task_wdt_init(DOG_S, true);
    esp_task_wdt_add(nullptr);
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);
    pinMode(PIN_BTN_A, INPUT_PULLUP);
    pinMode(PIN_BTN_B, INPUT_PULLUP);
    pinMode(PIN_LCD_BL, OUTPUT);
    digitalWrite(PIN_LCD_BL, LOW);
    map_sd_alone();
    shell_screen_only([] { app_stick_draw(AS_LOOK, 0, 0); });

    const uint32_t t0 = millis();
    int st = AS_LOOK, shown = AS_LOOK;
    unsigned shownPct = 0;
    bool usb = false, go = false;
    uint32_t hostMs = t0;                  /* a radio was on the port last */
    while (!go) {
        esp_task_wdt_reset();
        delay(10);
        const uint32_t last = s_lastMs;    /* (USB's task sets it: read before now, it is never after it) */
        const uint32_t now = millis();
        go = pressed();
        if (st == AS_LOOK) {
            if (map_sd_busy()) continue;
            st = stick_up();
            usb = st == AS_PLUG;
            hostMs = s_lastMs = millis();
        } else {
            const bool host = usb && tud_mounted() && !tud_suspended();
            if (host) hostMs = now;
            if (usb) st = as_state(host, s_bad, &S->gone, now - last);
            go = go || as_over(st, host, s_out, now - hostMs, now - last, now - t0);
        }
        const unsigned pct = st >= AS_OPEN ? sf_pct(S->gone.n, S->gone.all) : 0;
        if (st != shown || pct != shownPct) app_stick_draw(shown = st, shownPct = pct, S ? S->v.size : 0);
    }

    if (usb) tud_disconnect();
    s_stop = true;
    for (int i = 0; s_reader && !s_stopped && i < 100; i++) delay(10);      /* the card is let finish what it sends */
    esp_task_wdt_reset();
    port_home();
    esp_restart();
}

/* --------------------------------------------- SETTINGS > CAR APP, the console */
void app_stick_card(app_stick_card_t *o, bool look)
{
    static app_file_t *f;
    static int is = AS_LOOK;
    static uint32_t gen;
    if (!f) f = (app_file_t *)heap_caps_calloc(1, sizeof *f, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (f && map_sd_busy()) is = AS_LOOK;
    else if (f && (look || is == AS_LOOK || gen != map_sd_gen())) {
        gen = map_sd_gen();
        is = find_app(f);
    }
    *o = { f ? is : AS_NOCARD, f && is == AS_PLUG ? f->name : "", f && is == AS_PLUG ? f->size : 0 };
}

/* A restart now would cut somebody's files short; or bring back the firmware from before an update, which the new one has
 * to run a while to replace for good (mesh_ota.cpp otaRollbackTick). */
const char *app_stick_not_now(bool line)
{
    static bool s_kept;                    /* it is the Recon's own by now, until the next start at least */
    const char *const busy = sdfmt_busy(line);
    if (*busy) return busy;
    esp_ota_img_states_t st;
    if (!s_kept) s_kept = esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY;
    return s_kept ? "" : line ? "this firmware is new and not confirmed yet: in a minute" : "IN A MINUTE";
}

/* The word for the next start, and that start. The card is let go of first: every file on it closed. */
void app_stick_go(void)
{
    if (*app_stick_not_now(false)) return; /* (since the page was drawn) */
    shell_toast("USB STICK", C_ACCENT, 3000);
    map_sd_take("USB STICK");
    s_ask[0] = ASKED;
    s_ask[1] = ~ASKED;
    delay(50);
    esp_restart();
}

bool app_stick_console(const String &verb, const String &rest)
{
    if (verb != "appstick") return false;
    if (rest.length() && rest != "go") {
        Serial.println("ERR usage: appstick (the app file on the card), appstick go (the Recon is a USB stick with it, this port "
                       "with it, until a button is pressed)");
        return true;
    }
    const char *const wait = app_stick_not_now(true);
    app_stick_card_t c;
    app_stick_card(&c, true);
    if (c.is != AS_PLUG && c.is != AS_LOOK && !*sdfmt_busy(true)) {        /* another card since the Recon last looked? */
        map_sd_remount();
        map_sd_ready();
        app_stick_card(&c, true);
    }
    char z[16] = "";
    if (c.is == AS_PLUG) sf_size_text(z, sizeof z, c.size);
    if (c.is != AS_PLUG) Serial.printf("%s appstick: %s\n", rest.length() ? "ERR" : "OK", as_say(c.is));
    else if (!rest.length()) Serial.printf("OK appstick: %s, %s\n", c.name, z);
    else if (*wait) Serial.printf("ERR appstick: not now: %s\n", wait);
    else {
        Serial.printf("OK appstick: %s, %s. This port is a USB stick now; any button on the Recon gives it back\n", c.name, z);
        Serial.flush();
        delay(100);
        app_stick_go();
    }
    return true;
}

#endif
