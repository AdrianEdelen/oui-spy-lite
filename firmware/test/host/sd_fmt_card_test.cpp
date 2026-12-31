// sd_fmt_card_test.cpp - FORMAT CARD as it runs (lib/recon_shell/src/sd_fmt.cpp, built as it is, and the mount's own
// hooks cut from map_tiles.cpp: map_sd_ready to the file's end) on a card that is only here: the display's bus, the SD
// driver's calls, FreeRTOS and the clock are the test's (sdfmt_stub/), the card's task and the loop taking turns in
// simulated time. A new exFAT card, one in use, a blank one; none in; pulled out at every command and put back, or not,
// what it had not stored yet lost; another card put in meanwhile; one that is locked, worn out, slow, silent, left in
// the middle of a write and deaf to all but its end; a capture running; no memory: what the card has at the end (FatFs's
// own rules, sd_fmt_host.h), what is said of it, that nothing is left behind, that the bus is never used without its
// lock nor held while asleep, how long the loop and the display had to wait for it at most, and how long it goes on
// without a sleep (the loop has only half of their core then).
//
//   test/host/run_tests.sh
#include "sd_fmt_host.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "driver/sdmmc_defs.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "map_tiles.h"
#include "mode_ctl.h"
#include "rb_capture.h"
#include "sd_fmt.h"
#include "shell.h"

static int checks, fails;
static std::string T;                      /* the story being told */
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            if (fails < 60) {                                              \
                printf("FAIL %s:%d: %s: %s: ", __FILE__, __LINE__, T.c_str(), #cond); \
                printf(__VA_ARGS__);                                       \
                printf("\n");                                              \
            }                                                              \
        }                                                                  \
    } while (0)

/* ------------------------------------------------------------- the clock */
static uint64_t now_us = 10000000;         /* ten seconds since power-up */
uint32_t millis() { return (uint32_t)(now_us / 1000); }
uint32_t micros() { return (uint32_t)now_us; }

/* ------------------------------------------------------ the bus's lock */
static int s_lock;
static thread_local bool onTask;           /* this is the card's task, not the loop */
static uint64_t s_lockAt, mostHeld;        /* the longest the display had to wait for the task to let go of the bus */
void shell_spi_lock(void)
{
    if (!s_lock++) s_lockAt = now_us;
}
static bool stale(void);                   /* files closed, and whoever reads by map_sd_gen not told yet */
static bool csOut, csLow;                  /* the card's select pin, set by hand: driven at all, and low */
void shell_spi_unlock(void)
{
    CHECK(!csLow, "the card left selected: it takes the display's bytes for its own");
    CHECK(s_lock > 0, "the lock given back twice");
    CHECK(s_lock > 1 || !stale(), "the bus free with the files of a mount closed and map_sd_gen as it was");
    if (!--s_lock && onTask && now_us - s_lockAt > mostHeld) mostHeld = now_us - s_lockAt;
}

/* ------------------------------------------------- the task and the loop */
static std::mutex M;
static std::condition_variable CV;
static bool taskTurn, taskOn;
static std::thread taskThread;
static uint64_t taskWake, awakeAt, mostAwake;   /* the longest it went without a sleep */
static int tasks;
static bool noTask;
struct TaskOver {};

static void turn_to(bool task)
{
    std::unique_lock<std::mutex> l(M);
    taskTurn = task;
    CV.notify_all();
    CV.wait(l, [task] { return taskTurn != task; });
}
BaseType_t xTaskCreatePinnedToCore(void (*f)(void *), const char *, uint32_t stack, void *arg, uint32_t prio, TaskHandle_t *, int core)
{
    CHECK(!taskOn, "one task at a time");
    /* the loop's core, where the bus's interrupt is (map_sd_start), in turns with the loop */
    CHECK(core == 1 && prio == 1 && stack == 4096, "core %d, priority %u, %u bytes", core, prio, stack);
    if (noTask) return pdFAIL;
    if (taskThread.joinable()) taskThread.join();
    tasks++;
    taskOn = true;
    taskTurn = false;
    taskWake = now_us;
    taskThread = std::thread([=] {
        onTask = true;
        {
            std::unique_lock<std::mutex> l(M);
            CV.wait(l, [] { return taskTurn; });
        }
        try { f(arg); } catch (TaskOver &) {}
        std::unique_lock<std::mutex> l(M);
        taskOn = false;
        taskTurn = false;
        CV.notify_all();
    });
    return pdPASS;
}
void vTaskDelete(TaskHandle_t) { throw TaskOver(); }
uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 1500; }
static void slept(void)
{
    CHECK(!s_lock, "asleep with the bus held");
    if (now_us - awakeAt > mostAwake) mostAwake = now_us - awakeAt;
}
void vTaskDelay(TickType_t ms)
{
    CHECK(onTask && ms > 0, "the loop does not sleep so");
    slept();
    taskWake = now_us + (uint64_t)ms * 1000;
    {
        std::unique_lock<std::mutex> l(M);
        taskTurn = false;
        CV.notify_all();
        CV.wait(l, [] { return taskTurn; });
    }
    awakeAt = now_us;
}
/* the task's turn, when it is its time: until it sleeps or is over */
static void task_step(void)
{
    if (!taskOn || taskWake > now_us) return;
    awakeAt = now_us;
    turn_to(true);
    if (!taskOn) slept();
}
/* The start's mount, where it has a task of its own (map_sd_ready waits for it, and says its line). */
[[maybe_unused]] static volatile bool s_sdTask;
[[maybe_unused]] static void sdSay(void) {}
static uint64_t startOver;
void delay(uint32_t ms)                    /* the loop's */
{
    CHECK(!onTask, "the task does not wait so");
    if (now_us >= startOver) s_sdTask = false;
    for (const uint64_t end = now_us + (uint64_t)ms * 1000; now_us < end;) {
        task_step();
        const uint64_t next = taskOn && taskWake < end ? taskWake : end;
        if (next > now_us) now_us = next;
    }
}

static bool page;                          /* FORMAT CARD is on the screen */
static bool carPage;                       /* ... or CAR APP, which asks for the same looks */
static uint64_t mostPass;                  /* the longest pass of the loop */
static void pass(void)
{
    const uint64_t t = now_us;
    static uint64_t drawn;
    if (page && now_us - drawn >= 500000) {
        drawn = now_us;
        sdfmt_watch();
    }
    static uint64_t carDrawn;
    if (carPage && now_us - carDrawn >= 500000) {
        carDrawn = now_us;
        sdfmt_slot();
    }
    sdfmt_tick();
    if (now_us - t > mostPass) mostPass = now_us - t;
}
static bool until(const std::function<bool()> &is, uint32_t ms)
{
    for (const uint64_t end = now_us + (uint64_t)ms * 1000; now_us < end;) {
        task_step();
        pass();
        if (is()) return true;
        const uint64_t next = now_us + 4000;                /* the loop's next pass */
        now_us = taskOn && taskWake > now_us && taskWake < next ? taskWake : next;
    }
    return false;
}
static void run(uint32_t ms) { until([] { return false; }, ms); }

/* ------------------------------------------------------------ the memory */
static long live;
static bool noPsram, noInternal;
void *heap_caps_calloc(size_t a, size_t n, uint32_t caps)
{
    CHECK(caps & MALLOC_CAP_SPIRAM, "internal memory is the radios'");
    if (noPsram) return nullptr;
    live++;
    return calloc(a, n);
}
void heap_caps_free(void *p)
{
    if (p) live--;
    free(p);
}
size_t heap_caps_get_largest_free_block(uint32_t) { return noInternal ? 5000 : 30000; }

/* -------------------------------------------------------------- the card */
struct Real : Card {
    int serial;
    bool byByte = false;                   /* 2 GB and less: addressed in bytes */
    bool up = false;                       /* brought up since it was put in */
    bool refuses = false, drops = false;   /* every write answered with an error; taken and not kept */
    /* In a write of many sectors that was cut off it waits for the next one or for FD, the end of them: it hears no
     * command, and whatever else comes is the start of a sector to it, 514 bytes long. While it stores it is deaf. */
    bool inRun = false;
    int owed = 0;
    uint64_t busy = 0;
    uint32_t ends = 5000;                  /* ... after FD for so long, in us */
    int mess = 0;                          /* so many times it answers the one that starts it over in a mess */
    void hears(uint8_t b)
    {
        if (!up || now_us < busy) return;
        if (owed) { owed--; return; }
        if (!inRun || b == 0xFF) return;
        if (b == 0xFD) inRun = false, busy = now_us + ends;
        else owed = 514;
    }
    std::set<uint32_t> bad, dead;          /* sectors that do not keep; that are refused */
    std::deque<std::pair<uint32_t, Sector>> newest;   /* written last, and what was there: lost when it is pulled out */
    long writes = 0;
    Real(uint32_t sectors, int s) : Card{ sectors, {} }, serial(s) {}
    ~Real();                               /* (a story over: out of the slot) */
};
static Real *slot;                         /* the one that is in */
Real::~Real() { if (slot == this) slot = nullptr; }
static int devs;                           /* those who drive the card's select pin */
static long cmds;
static int slowMs, slowEvery;              /* every so many writes the card is busy so long */
static std::function<void()> before;       /* before each command that moves data */

static void pull(int lost = 0)
{
    if (!slot) return;
    for (; lost > 0 && !slot->newest.empty(); lost--) {
        slot->put(slot->newest.back().first, slot->newest.back().second.data());
        slot->newest.pop_back();
    }
    slot->newest.clear();
    slot->up = slot->inRun = false;                         /* (no power: it has forgotten all that) */
    slot->owed = 0;
    slot->busy = 0;
    slot = nullptr;
}

uint32_t esp_random(void)
{
    static uint32_t r = 0x2545F491;
    return r = r * 1664525 + 1013904223;
}
esp_err_t gpio_set_direction(gpio_num_t pin, int mode)
{
    CHECK(s_lock && pin == PIN_SD_CS && mode == GPIO_MODE_OUTPUT, "pin %d", pin);
    csOut = true;
    return ESP_OK;
}
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    CHECK(s_lock && pin == PIN_SD_CS && (csOut || level), "pin %d, not driven", pin);
    csLow = !level;
    return ESP_OK;
}
/* the bare bus, its bytes one by one */
static bool raw, rawMine;
static int rawHz;
esp_err_t spi_bus_add_device(int host, const spi_device_interface_config_t *c, spi_device_handle_t *out)
{
    CHECK(s_lock && !raw && !devs && host == SPI2_HOST && c->spics_io_num == -1 && c->queue_size > 0, "%d have the card already", devs);
    CHECK(c->clock_speed_hz >= 100000 && c->clock_speed_hz <= 20000000, "%d Hz", c->clock_speed_hz);
    raw = true;
    rawHz = c->clock_speed_hz;
    *out = &raw;
    return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t d)
{
    CHECK(s_lock && raw && !rawMine && d == &raw, "not there");
    raw = false;
    return ESP_OK;
}
esp_err_t spi_device_acquire_bus(spi_device_handle_t, uint32_t)
{
    CHECK(s_lock && raw && !rawMine, "not there");
    rawMine = true;
    return ESP_OK;
}
void spi_device_release_bus(spi_device_handle_t)
{
    CHECK(rawMine && !csLow, "the card left selected");
    rawMine = false;
}
esp_err_t spi_device_polling_transmit(spi_device_handle_t, spi_transaction_t *t)
{
    CHECK(s_lock && rawMine && t->length && t->length % 32 == 0 && !((uintptr_t)t->tx_buffer & 3), "whole words: %zu bits", t->length);
    for (size_t i = 0; i < t->length / 8; i++) {
        now_us += 8000000 / rawHz;
        if (slot && csLow) slot->hears(((const uint8_t *)t->tx_buffer)[i]);
    }
    now_us += 15;
    return ESP_OK;
}
const char *esp_err_to_name(esp_err_t e) { return e == ESP_OK ? "ESP_OK" : e == ESP_ERR_TIMEOUT ? "ESP_ERR_TIMEOUT" : "ESP_ERR"; }
esp_err_t sdspi_host_init_device(const sdspi_device_config_t *d, sdspi_dev_handle_t *out)
{
    CHECK(s_lock, "the bus not locked");
    CHECK(!devs && d->gpio_cs == PIN_SD_CS && d->host_id == SPI2_HOST, "%d have the card already", devs);
    devs++;
    *out = 77;
    return ESP_OK;
}
esp_err_t sdspi_host_remove_device(sdspi_dev_handle_t h)
{
    CHECK(s_lock && devs == 1 && h == 77, "not there");
    devs--;
    csOut = false;                                          /* (it leaves the pin an input) */
    return ESP_OK;
}
esp_err_t sdspi_host_set_card_clk(int h, uint32_t)
{
    CHECK(s_lock && h == 77, "the bus not locked");
    return ESP_OK;
}
esp_err_t sdspi_host_do_transaction(int h, sdmmc_command_t *c)
{
    CHECK(s_lock, "the bus not locked");
    CHECK(devs == 1 && h == 77, "no such device");
    cmds++;
    now_us += 300;
    const bool w = c->opcode == MMC_WRITE_BLOCK_SINGLE || c->opcode == MMC_WRITE_BLOCK_MULTIPLE,
               r = c->opcode == MMC_READ_BLOCK_SINGLE || c->opcode == MMC_READ_BLOCK_MULTIPLE;
    if ((w || r) && before) before();
    if (!slot) return w ? ESP_ERR_NOT_FOUND : ESP_ERR_TIMEOUT;
    if (now_us < slot->busy) return ESP_ERR_INVALID_RESPONSE;       /* (its line held low reads as an answer) */
    if (slot->inRun) {
        for (int i = 0; i < 14; i++) slot->hears(i ? 0 : 0x40);     /* a command's bytes */
        now_us += 20000;
        return ESP_ERR_TIMEOUT;
    }
    if (c->opcode == MMC_GO_IDLE_STATE && slot->mess && slot->mess--) return ESP_ERR_INVALID_RESPONSE;
    if (c->opcode == MMC_GO_IDLE_STATE) slot->up = true;
    if (!slot->up) {
        now_us += 20000;
        return ESP_ERR_TIMEOUT;
    }
    if (!w && !r) return ESP_OK;
    const uint32_t n = (uint32_t)(c->datalen / SF_SEC), at = slot->byByte ? c->arg / SF_SEC : c->arg;
    CHECK(n >= 1 && n <= 16 && c->blklen == SF_SEC && c->datalen == n * SF_SEC && (n == 1) == (c->opcode == (w ? 24u : 17u)), "%u sectors", n);
    CHECK((uint64_t)at + n <= slot->n, "sector %u of %u", at + n, slot->n);
    CHECK(!slot->byByte || c->arg % SF_SEC == 0, "a byte address");
    if (w) {
        CHECK(c->timeout_ms > 0 && (n + 1) * (uint64_t)c->timeout_ms < 5000, "%u times %d ms: the watchdog", n + 1, c->timeout_ms);
        slot->writes++;
        if (slowMs && slot->writes % slowEvery == 0) {
            const uint64_t ready = now_us + (uint64_t)slowMs * 1000;
            now_us += (uint64_t)std::min(slowMs, c->timeout_ms) * 1000;
            if (slowMs > c->timeout_ms) {                   /* (the driver goes, and says nothing to the card) */
                slot->busy = ready;
                slot->inRun = n > 1;
                return ESP_ERR_TIMEOUT;
            }
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *b = (uint8_t *)c->data + i * SF_SEC;
        now_us += 400;                                      /* 512 bytes at 20 MHz, and the card's answer */
        if (r) {
            memcpy(b, slot->get(at + i).data(), SF_SEC);
            continue;
        }
        if (slot->refuses || slot->dead.count(at + i)) {
            slot->inRun = n > 1;
            return ESP_FAIL;
        }
        if (slot->drops || slot->bad.count(at + i)) continue;
        slot->newest.push_back({ at + i, slot->get(at + i) });
        if (slot->newest.size() > 64) slot->newest.pop_front();
        slot->put(at + i, b);
    }
    return ESP_OK;
}
esp_err_t sdmmc_card_init(const sdmmc_host_t *host, sdmmc_card_t *card)
{
    memset(card, 0, sizeof *card);
    card->host = *host;
    host->set_card_clk(host->slot, 400);
    for (uint32_t op : { 0u, 8u, 58u, 9u, 10u }) {
        sdmmc_command_t c = {};
        c.opcode = op;
        const esp_err_t e = host->do_transaction(host->slot, &c);
        if (e != ESP_OK) return e;
    }
    card->ocr = slot->byByte ? 0 : SD_OCR_SDHC_CAP;
    card->csd.capacity = (int)slot->n;
    card->cid.mfg_id = 3;
    card->cid.serial = slot->serial;
    snprintf(card->cid.name, sizeof card->cid.name, "TEST");
    card->is_mem = 1;
    host->set_card_clk(host->slot, 20000);
    return ESP_OK;
}
esp_err_t sdmmc_get_status(sdmmc_card_t *card)
{
    sdmmc_command_t c = {};
    c.opcode = MMC_SEND_STATUS;
    return card->host.do_transaction(card->host.slot, &c);
}
esp_err_t sdmmc_read_sectors(sdmmc_card_t *card, void *dst, size_t lba, size_t n)
{
    sdmmc_command_t c = {};
    c.opcode = n == 1 ? MMC_READ_BLOCK_SINGLE : MMC_READ_BLOCK_MULTIPLE;
    c.arg = (uint32_t)(card->ocr & SD_OCR_SDHC_CAP ? lba : lba * SF_SEC);
    c.data = dst;
    c.datalen = n * SF_SEC;
    c.blklen = SF_SEC;
    return card->host.do_transaction(card->host.slot, &c);
}

/* ------------------------------------------------------------- the mount */
/* map_tiles.cpp's own hooks, on these; sdMount and sdUnmount as it has them, as far as the card goes. */
typedef uint8_t BYTE;
typedef uint32_t DWORD;
typedef int FRESULT;
#define FF_MIN_SS 512
#define FF_MAX_SS 512
struct FATFS { DWORD n_fatent, free_clst, csize; BYTE fs_type; };
struct FF_DIR { struct { FATFS *fs; } obj; };
enum { FR_OK, FR_NOT_READY, FS_FAT16 = 2, FS_FAT32 = 3 };
static FATFS fs;
static struct { bool valid; } s_cache[4];
static void *s_mx = &fs;
static bool s_sdOk, s_remount = true, s_tilesDir;
static int s_nmiss, s_missAt;
static uint32_t s_version, s_sdGen;
static char s_sdState[40];
static sdmmc_card_t *s_card, mounted;
static int s_files;                        /* open on the card: packs, the log */
void map_tiles_begin(void) {}
const char *map_sd_state(void) { return s_sdState; }
void map_tiles_lock(void) {}
void map_tiles_unlock(void) {}
static BYTE ff_diskio_get_pdrv_card(const sdmmc_card_t *c) { return c == &mounted ? 1 : 0xff; }
static int f_opendir(FF_DIR *d, const char *p)
{
    CHECK(s_lock && !strcmp(p, "1:/"), "%s", p);
    d->obj.fs = &fs;
    return FR_OK;
}
static int f_closedir(FF_DIR *) { return FR_OK; }
static int f_getfree(const char *, DWORD *n, FATFS **f) { return *n = fs.free_clst, *f = &fs, FR_OK; }

static void sdUnmount(void)
{
    CHECK(!s_sdTask, "taken away under the start's mount");
    s_files = 0;
    if (s_card) sdspi_host_remove_device(mounted.host.slot);
    s_card = nullptr;
    s_sdOk = false;
}
static int mounts;
static uint32_t s_genOpen;                 /* map_sd_gen of the files open last */
static bool stale(void) { return !s_sdOk && s_sdGen == s_genOpen; }

static void sdMount(void)
{
    shell_spi_lock();
    sdUnmount();
    s_sdGen++;
    mounts++;
    now_us += 60000;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.gpio_cs = PIN_SD_CS;
    sdspi_host_init_device(&dev, &host.slot);
    const std::function<void()> b = before;
    before = nullptr;
    const esp_err_t e = sdmmc_card_init(&host, &mounted);
    const Vol v = e == ESP_OK ? ff_mount(*slot) : Vol();
    before = b;
    s_card = &mounted;
    if (!v.fmt) {
        sdUnmount();
        snprintf(s_sdState, sizeof s_sdState, "%s", e == ESP_OK ? "CARD NOT FAT32" : "NO CARD");
    } else {
        fs = { v.clusters + 2, v.freeN, v.spc, (BYTE)(v.fmt == 32 ? FS_FAT32 : FS_FAT16) };
        s_files = 3;
        s_sdOk = true;
        s_genOpen = s_sdGen;
        snprintf(s_sdState, sizeof s_sdState, "SD READY");
    }
    shell_spi_unlock();
}
#include "map_sd_hooks.inc"                /* map_sd_ready ... to the end of map_tiles.cpp */

/* ---------------------------------------------------- the others' doings */
static bool capOn, cardBusy, dlOn;
static int newCards;
bool rb_cap_on(void) { return capOn; }
bool modectl_card_busy(void) { return cardBusy; }
void modectl_card_new(void) { newCards++; }
bool map_dl_active(void) { return dlOn; }
uint16_t ui_accent_px = 0x07E0;
static std::string toast, out;
void shell_toast(const char *t, uint16_t, uint32_t) { toast = t; }
int HostSerial::availableForWrite() { return 4096; }
HostSerial::operator bool() const { return true; }
size_t HostSerial::write(const uint8_t *b, size_t n)
{
    CHECK(!onTask, "the loop alone prints");
    out.append((const char *)b, n);
    return n;
}
HostSerial Serial;

/* --------------------------------------------------------------- telling */
static std::string lines;                  /* every line ever printed, for the JSON check */
static std::string say(const char *rest)
{
    out.clear();
    const uint64_t t = now_us;
    CHECK(sdfmt_console("sdfmt", rest), "its verb");
    if (strcmp(rest, "") && now_us - t > mostPass) mostPass = now_us - t;   /* (sdfmt alone waits for its answer) */
    lines += out;
    return out;
}
static bool has(const std::string &s, const char *t) { return s.find(t) != std::string::npos; }
static sdfmt_info_t info(void)
{
    sdfmt_info_t i;
    sdfmt_info(&i);
    return i;
}
/* `sdfmt yes`, and the loop going on until it is over; what was printed */
static std::string format(uint32_t ms = 3600000)
{
    std::string s = say("yes");
    out.clear();
    CHECK(until([] { return !info().running; }, ms), "over within %u s", ms / 1000);
    lines += out;
    return s + out;
}

/* a card as it comes */
static void exfat(Real &c)
{
    uint8_t b[SF_SEC] = {};
    b[450] = 0x07, sf_u32(b, 454, 32768), sf_u32(b, 458, c.n - 32768), b[510] = 0x55, b[511] = 0xAA;
    c.put(0, b);
    uint8_t v[SF_SEC] = { 0xEB, 0x76, 0x90, 'E', 'X', 'F', 'A', 'T', ' ', ' ', ' ' };
    v[510] = 0x55, v[511] = 0xAA;
    c.put(32768, v);
    for (uint32_t i = 32800; i < 60000; i += 97) c.put(i, v);
}
/* FAT32 with files on it */
static void used(Real &c, uint32_t clusters)
{
    sf_layout_t l;
    sf_layout(c.n, &l);
    uint8_t b[SF_SEC];
    uint32_t at;
    for (int i = 0; i < SF_PUTS; i++) {
        sf_put(&l, i, 0x11112222, 0, &at, b);
        if (at == SF_LINE + 1) sf_u32(b, 488, l.clusters - 1 - clusters);
        c.put(at, b);
    }
    memset(b, 0x41, sizeof b);
    for (uint32_t i = 1; i < 20; i++) c.put(l.fat1 + i, b), c.put(l.fat1 + l.fat + i, b), c.put(l.data + i, b);
}
/* formatted, and nothing of before where it matters */
static void whole(const Real &c)
{
    sf_layout_t l;
    sf_layout(c.n, &l);
    const Vol v = ff_mount(c);
    CHECK(v.fmt == 32 && v.spc == l.spc && v.data == l.data && v.freeN == l.clusters - 1, "FAT%d %s", v.fmt, v.why);
    const std::set<uint32_t> want = { 0, SF_LINE, SF_LINE + 1, SF_LINE + 2, SF_LINE + 6, SF_LINE + 7, SF_LINE + 8, l.fat1, l.fat1 + l.fat, l.data };
    std::set<uint32_t> has;
    for (const auto &e : c.s)
        if (e.first < l.head || e.first >= l.tail) has.insert(e.first);
    CHECK(has == want, "%zu sectors with something in them, the first too many %u", has.size(), [&] {
        for (uint32_t x : has) if (!want.count(x)) return x;
        return 0u;
    }());
}
/* a new story: an empty slot, everyone idle, nothing known */
static void tell(const char *name)
{
    T = name;
    before = nullptr;
    pull();
    page = false;
    run(130000);                                            /* what was seen before is long ago */
    map_sd_remount();
    map_sd_ready();
    capOn = cardBusy = dlOn = noTask = noPsram = noInternal = false;
    slowMs = 0;
    toast.clear();
    out.clear();
    CHECK(!info().running && !taskOn && !devs && !raw && !live && !s_taken, "nothing left of the last one (%d devices, %ld blocks)", devs + raw, live);
}
static void put_in(Real &c, bool boot = true)               /* boot: there when the Recon looks for it at power-up */
{
    slot = &c;
    c.up = false;
    if (!boot) return;
    map_sd_remount();
    map_sd_ready();
}

int main(int argc, char **argv)            /* argv[1]: a file for every line printed (run_tests.sh: is each one JSON) */
{
    char name[96];

    {   tell("a new 64 GB card");
        Real c(124735488, 1);
        exfat(c);
        put_in(c);
        CHECK(map_sd_in() == 1 && !strcmp(map_sd_state(), "CARD NOT FAT32"), "%s", s_sdState);
        page = true;
        CHECK(until([] { return info().known; }, 1500), "looked at");
        sdfmt_info_t i = info();
        CHECK(i.in && i.bytes == 124735488ull * 512 && !i.mounted && i.on == SF_ON_EXFAT && !i.busy[0] && !i.running && i.last == -1, "%s", sf_on_word(i.on));
        const int m = mounts;
        run(9000);
        CHECK(mounts == m && info().in && tasks >= 5, "mounted once and not again (%d), looked at every 2 s (%d)", mounts - m, tasks);
        mostPass = mostHeld = mostAwake = 0;
        std::string s = say("yes");
        CHECK(has(s, "SDFMT {\"state\":\"formatting\",\"pct\":0") && !has(s, "ERR"), "%s", s.c_str());
        CHECK(info().running, "under way");
        CHECK(until([] { return info().pct >= 10; }, 5000), "it gets on");
        snprintf(name, sizeof name, "FORMAT %u%%", info().pct);
        CHECK(!strcmp(map_sd_state(), name) && !map_sd_ready() && map_sd_taken(), "%s", s_sdState);
        const int k = mounts;
        map_sd_remount();                                   /* `mapsd`, `log mount`: not before it is over */
        CHECK(!map_sd_ready() && mounts == k, "not mounted meanwhile");
        CHECK(info().left_s > 2 && info().left_s < 60, "%u s left", info().left_s);
        CHECK(has(say(""), "OK sdfmt: formatting, ") && has(say("yes"), "ERR sdfmt: formatting already"), "%s", out.c_str());
        const uint64_t t = now_us;
        out.clear();
        unsigned last = 0;
        CHECK(until([&] { const unsigned p = info().pct; const bool back = info().running && p < last; last = p; return back || !info().running; }, 600000) && !info().running, "over");
        size_t n = 0;
        for (size_t at = 0; (at = out.find("\"state\":\"formatting\"", at)) != std::string::npos; at++) n++;
        CHECK(n + 2 >= (now_us - t) / 1000000, "%zu lines in %llu s", n, (unsigned long long)((now_us - t) / 1000000));
        CHECK(has(out, "SDFMT {\"state\":\"done\",\"card\":\"64 GB\"") && has(out, "OK sdfmt: the 64 GB card is FAT32 now"), "%s", out.c_str());
        lines += out;
        whole(c);
        i = info();
        CHECK(i.mounted && i.on == SF_ON_FAT32 && i.usedKnown && !i.used && i.last == SF_E_OK && i.last_s > 5, "in use again");
        CHECK(toast == "CARD FORMATTED" && newCards == 1 && s_files && !strcmp(s_sdState, "SD READY"), "%s", s_sdState);
        printf("a 64 GB card: %u s; at most: a loop pass %.1f ms, the bus held %.1f ms, no sleep for %.1f ms\n", i.last_s, mostPass / 1e3, mostHeld / 1e3, mostAwake / 1e3);
        CHECK(mostHeld < 12000 && mostAwake < 40000, "the display and the loop wait no longer than that");
        CHECK(mostPass < 70000, "the loop stops for the new mount alone");
        CHECK(has(say(""), "64 GB card in, FAT32, in use"), "%s", out.c_str());
        run(5000);
        CHECK(info().mounted && info().last == SF_E_OK, "as it was");
    }
    {   tell("a card in use, its page open");
        Real c(62333952, 2);
        used(c, 1000);
        put_in(c);
        CHECK(map_sd_in() == 2 && s_files, "%s", s_sdState);
        page = true;
        run(3000);
        sdfmt_info_t i = info();
        CHECK(i.mounted && i.usedKnown && i.used == 1000ull * 64 * 512, "%llu used", (unsigned long long)i.used);
        const uint32_t gen = map_sd_gen();
        mostPass = 0;
        say("yes");
        CHECK(!s_files && map_sd_gen() != gen, "every file on it closed, and who had one can tell");
        out.clear();
        CHECK(until([] { return !info().running; }, 600000) && has(out, "OK sdfmt: the 32 GB card is FAT32 now"), "%s", out.c_str());
        CHECK(mostPass < 70000, "%.1f ms", mostPass / 1e3);
        whole(c);
        CHECK(info().mounted && !info().used, "empty, and in use");
    }
    {   tell("a 2 GB card, by the console alone");
        Real c(3862528, 3);
        c.byByte = true;
        used(c, 5);
        put_in(c);
        const std::string s = format();
        CHECK(has(s, "OK sdfmt: the 2 GB card"), "%s", s.c_str());
        whole(c);
    }
    {   tell("a blank card of 64 MB, put in while the page is open");
        Real c(131072, 4);
        page = true;
        run(3000);
        CHECK(info().known && !info().in, "none in");
        put_in(c, false);
        CHECK(until([] { return info().in; }, 2600), "seen within its 2 s");
        CHECK(info().on == SF_ON_NOTHING && map_sd_in() == 1, "%s", sf_on_word(info().on));
        CHECK(has(format(), "OK sdfmt"), "%s", out.c_str());
        whole(c);
        pull();
        CHECK(until([] { return !info().in; }, 2600) && info().known && !strcmp(s_sdState, "NO CARD"), "out again: %s", s_sdState);
    }
    {   tell("the page opened again long after, another card in by now");
        Real c(62333952, 41), d(124735488, 42);
        exfat(c), exfat(d);
        put_in(c);
        page = true;
        run(3000);
        CHECK(info().in && info().bytes == 62333952ull * 512, "the first one");
        page = false;
        run(60000);
        pull(), put_in(d, false);
        page = true;
        sdfmt_watch();
        CHECK(!info().known && !info().in, "the first one is not shown as if it were there");
        CHECK(until([] { return info().in; }, 1000) && info().bytes == 124735488ull * 512, "the one that is in");
    }
    {   tell("a FAT32 card put in while the page is open");
        Real c(62333952, 5);
        used(c, 7);
        page = true;
        run(3000);
        put_in(c, false);
        CHECK(until([] { return info().mounted; }, 2600) && map_sd_in() == 2, "mounted as at power-up");
    }
    {   tell("cards put in, changed and pulled out while CAR APP is open");
        Real c(62333952, 6), d(124735488, 7);
        used(c, 7), used(d, 9);
        carPage = true;
        run(3000);
        CHECK(!sdfmt_open() && map_sd_in() == 0, "FORMAT CARD is not open, and no card is in");
        const uint32_t none = map_sd_gen();
        put_in(c, false);
        CHECK(until([] { return map_sd_in() == 2; }, 2600) && map_sd_gen() != none, "mounted: whoever looks for a file sees another mount");
        const uint32_t first = map_sd_gen();
        run(10000);
        CHECK(map_sd_gen() == first, "and left alone from then on");
        pull(), put_in(d, false);
        CHECK(until([&] { return map_sd_in() == 2 && map_sd_gen() != first; }, 5200), "another one in its place");
        pull();
        CHECK(until([] { return map_sd_in() == 0; }, 2600), "out");
        carPage = false;
        run(3000);
        put_in(d, false);
        run(10000);
        CHECK(map_sd_in() == 0, "and nothing looks once the page is closed");
        CHECK(!sdfmt_busy(false)[0], "nobody has it");
        say("yes");
        CHECK(!strcmp(sdfmt_busy(false), "FORMATTING") && has(sdfmt_busy(true), "being formatted"), "the formatter has: %s", sdfmt_busy(false));
        CHECK(until([] { return !info().running; }, 600000) && !sdfmt_busy(false)[0], "and has no more");
    }
    {   tell("a card put in that has taken the display's bytes for commands");
        Real c(62333952, 51);
        exfat(c);
        c.mess = 1;
        put_in(c, false);
        CHECK(has(say(""), "OK sdfmt: 32 GB card in, EXFAT on it"), "asked once more: %s", out.c_str());
        pull();
        map_sd_remount(), map_sd_ready();
        const long n = cmds;
        CHECK(has(say(""), "\"state\":\"none\"") && cmds - n < 6, "an empty slot is asked once (%ld commands)", cmds - n);
    }
    for (int owed : { 0, 1, 300, 513 }) {
        snprintf(name, sizeof name, "left in the middle of a write by a restart, %d bytes of a sector to come", owed);
        tell(name);
        Real c(62333952, 52);
        slot = &c;
        c.up = c.inRun = true;
        c.owed = owed;
        map_sd_remount();
        CHECK(!map_sd_ready(), "the mount hears nothing of it");
        CHECK(has(say(""), "OK sdfmt: 32 GB card in, NOTHING on it"), "%s", out.c_str());
        CHECK(has(format(), "OK sdfmt: the 32 GB card is FAT32 now"), "%s", out.c_str());
        whole(c);
    }
    {   tell("asked for while the start's mount is at it");
        Real c(62333952, 53);
        used(c, 3);
        put_in(c);
        s_sdTask = true, startOver = now_us + 300000;
        map_sd_ready();
        if (!s_sdTask) {                                    /* (it has a task of its own here: this waited) */
            s_sdTask = true, startOver = now_us + 300000;
            CHECK(has(say("yes"), "\"state\":\"formatting\"") && !s_sdTask, "after it: %s", out.c_str());
            CHECK(until([] { return !info().running; }, 600000) && info().last == SF_E_OK, "over");
            whole(c);
        }
        s_sdTask = false;
    }
    {   tell("`mapsd` while the slot is looked at");
        Real c(62333952, 54);
        exfat(c);
        put_in(c);
        page = true;
        run(3000);
        CHECK(until([] { return taskOn; }, 3000), "a look");
        const int m = mounts;
        map_sd_remount();
        CHECK(!map_sd_ready() && mounts == m, "not under it");
        run(1000);
        map_sd_ready();
        CHECK(mounts == m + 1, "and once it is over, once (%d)", mounts - m);
        page = false;
        run(3000);
        map_sd_remount();                                   /* asked for, not done yet, and the formatter takes it */
        map_sd_take(NULL);
        CHECK(!map_sd_ready() && mounts == m + 1, "not under it");
        map_sd_give(false);
        map_sd_ready();
        CHECK(mounts == m + 2, "done after it (%d)", mounts - m);
    }
    {   tell("no card");
        CHECK(has(say(""), "SDFMT {\"state\":\"none\"") && has(out, "ERR sdfmt: no card in the slot"), "%s", out.c_str());
        const std::string s = format();
        CHECK(has(s, "ERR sdfmt: no card in the slot") && info().last == SF_E_NONE && toast == "FORMAT FAILED: NO CARD IN", "%s", s.c_str());
        CHECK(has(say("now"), "ERR usage: sdfmt"), "%s", out.c_str());
        CHECK(!sdfmt_console("sdfmts", "") && !sdfmt_console("map", ""), "other verbs");
    }
    {   tell("too small");
        Real c(62500, 6);
        used(c, 0), c.s.clear();
        put_in(c);
        const std::string s = format();
        CHECK(has(s, "too small") && !c.writes, "%s", s.c_str());
    }
    {   tell("pulled out half way and left out");
        Real c(62333952, 7);
        exfat(c);
        put_in(c);
        page = true;
        run(2000);
        say("yes");
        CHECK(until([] { return info().pct >= 40; }, 60000), "half way");
        pull(8);
        const uint64_t t = now_us;
        out.clear();
        CHECK(until([] { return !info().running; }, 20000) && now_us - t < 5000000, "given up after %.1f s", (now_us - t) / 1e6);
        CHECK(has(out, "ERR sdfmt: the card was pulled out") && toast == "FORMAT FAILED: CARD PULLED OUT" && info().last == SF_E_PULLED, "%s", out.c_str());
        lines += out;
        run(1000);
        CHECK(info().known && !info().in && !strcmp(s_sdState, "NO CARD"), "%s", s_sdState);
        CHECK(!ff_mount(c).fmt, "nothing on it to open");
        put_in(c, false);
        CHECK(until([] { return info().in; }, 2600) && info().on == SF_ON_NOTHING, "%s", sf_on_word(info().on));
        CHECK(has(format(), "OK sdfmt"), "and formatted again");
        whole(c);
    }
    {   /* out and in again at every command of the last 70, and here and there before: what it had not stored is lost */
        Real ref(131072, 8);
        tell("counting the commands");
        put_in(ref);
        long all = 0;
        before = [&] { all++; };
        format();
        before = nullptr;
        std::vector<long> at_k;
        for (long k = 1; k < all - 70; k += 1 + all / 23) at_k.push_back(k);
        for (long k = all - 70; k <= all; k++) at_k.push_back(k);
        sf_layout_t l;
        sf_layout(131072, &l);
        uint8_t junk[SF_SEC];
        memset(junk, 0xE5, sizeof junk);
        for (long k : at_k) {
            snprintf(name, sizeof name, "out at command %ld of %ld, in again", k, all);
            tell(name);
            Real c(131072, 8);
            for (uint32_t i = 0; i < l.head; i++) c.put(i, junk);       /* something to lose wherever it is cleared */
            for (uint32_t i = l.tail; i < l.sectors; i++) c.put(i, junk);
            put_in(c);
            long at = 0;
            uint64_t back = 0;
            before = [&] {
                if (++at == k) pull(16), back = now_us + 900000;
            };
            say("yes");
            out.clear();
            CHECK(until([&] {
                if (back && now_us >= back) put_in(c, false), back = 0;
                return !info().running;
            }, 60000), "over");
            before = nullptr;
            CHECK(has(out, "OK sdfmt") && has(out, "brought up again "), "%s", out.c_str());
            whole(c);
        }
    }
    {   tell("another card put in half way");
        Real c(62333952, 9), d(62333952, 10);
        exfat(c), used(d, 9);
        const auto was = d.s;
        put_in(c);
        say("yes");
        until([] { return info().pct >= 30; }, 60000);
        pull(8), put_in(d, false);
        out.clear();
        CHECK(until([] { return !info().running; }, 20000) && info().last == SF_E_OTHER, "%s", out.c_str());
        CHECK(d.s == was && !d.writes, "nothing was written to it");
        CHECK(map_sd_in() == 2 && info().mounted, "and it is in use now: %s", s_sdState);
    }
    {   tell("another card than the one the page shows");
        Real c(62333952, 11), d(124735488, 12);
        exfat(c), exfat(d);
        const auto was = d.s;
        put_in(c);
        page = true;
        run(3000);
        pull(), put_in(d, false);
        const std::string s = format();                     /* within the 2 s of the last look */
        CHECK(has(s, "another card is in now") && d.s == was && !d.writes, "%s", s.c_str());
        CHECK(until([] { return info().in && info().bytes == 124735488ull * 512; }, 2600), "that one is shown");
        CHECK(has(format(), "OK sdfmt: the 64 GB card"), "and now it is the one that is meant");
        whole(d);
    }
    {   tell("FORMAT pressed while the slot is looked at");
        Real c(62333952, 13);
        exfat(c);
        put_in(c);
        page = true;
        run(3000);
        CHECK(until([] { return taskOn; }, 3000), "a look");
        mostPass = 0;
        const int m = mounts;
        const std::string s = say("yes");
        CHECK(has(s, "\"state\":\"formatting\"") && info().running && has(say("yes"), "ERR sdfmt: formatting already"), "%s", s.c_str());
        CHECK(mostPass < 1000, "the loop did not wait: %.1f ms", mostPass / 1e3);
        CHECK(until([] { return !info().running; }, 600000) && mounts == m + 1, "once over, formatted");
        whole(c);
    }
    {   tell("write protected, FAT32");
        Real c(62333952, 14);
        used(c, 4);
        c.refuses = true;
        const auto was = c.s;
        put_in(c);
        const std::string s = format();
        CHECK(has(s, "takes no writes") && has(s, "READ ONLY") && info().last == SF_E_LOCKED && c.s == was, "%s", s.c_str());
        CHECK(map_sd_in() == 2 && info().mounted && s_files, "in use as before");
    }
    {   tell("takes everything, keeps nothing");
        Real c(62333952, 15);
        exfat(c);
        c.drops = true;
        put_in(c);
        const std::string s = format();
        CHECK(has(s, "takes no writes") && c.writes == 1, "%s (%ld writes)", s.c_str(), c.writes);
    }
    {   tell("worn out: a sector that does not keep");
        sf_layout_t l;
        sf_layout(62333952, &l);
        for (uint32_t bad : { l.data, l.fat1 + l.fat, (uint32_t)SF_LINE + 1, 0u }) {
            Real c(62333952, 16);
            exfat(c);
            put_in(c);
            if (!bad) before = [&] { if (c.writes > 2) c.bad.insert(0); };   /* from the third write on */
            else c.bad.insert(bad);
            const std::string s = format();
            before = nullptr;
            CHECK(has(s, "does not keep") && info().last == SF_E_WORN, "sector %u: %s", bad, s.c_str());
            pull();
        }
        Real c(62333952, 17);
        put_in(c);
        c.dead.insert(l.fat1 + 5000);
        const std::string s = format();
        CHECK(has(s, "worn out") && info().last == SF_E_WORN, "a write refused in the middle: %s", s.c_str());
        CHECK(map_sd_in() == 1, "and the mount after it hears the card: %s", s_sdState);
    }
    for (int ms : { 240, 400, 490 }) {
        snprintf(name, sizeof name, "busy for %d ms now and then", ms);
        tell(name);
        Real c(62333952, 18);
        exfat(c);
        put_in(c);
        slowMs = ms, slowEvery = 37;
        mostAwake = mostHeld = 0;
        const std::string s = format();
        CHECK(has(s, "OK sdfmt") && has(s, ms > 250 ? "brought up again 1 times" : "brought up again 0 times"), "%s", s.c_str());
        CHECK(mostAwake < 4600000 && mostHeld < 600000, "no sleep for %.1f ms, the bus %.1f ms", mostAwake / 1e3, mostHeld / 1e3);
        whole(c);
    }
    {   tell("slow to end a write as well");
        Real c(62333952, 55);
        exfat(c);
        c.ends = 200000;
        put_in(c);
        slowMs = 300, slowEvery = 500;
        const std::string s = format();
        CHECK(has(s, "OK sdfmt") && has(s, "brought up again 1 times"), "%s", s.c_str());
        whole(c);
    }
    {   tell("busy for a second again and again");
        Real c(62333952, 19);
        put_in(c);
        slowMs = 1000, slowEvery = 3;
        const uint64_t t = now_us;
        const std::string s = format();
        CHECK(has(s, "ERR sdfmt: the card stopped answering") && info().last == SF_E_QUIET, "%s", s.c_str());
        CHECK(now_us - t < 120000000, "given up after %.0f s", (now_us - t) / 1e6);
    }
    for (const char *who : { "CAPTURE RUNNING", "FILES IN USE", "MAPS DOWNLOADING" }) {
        snprintf(name, sizeof name, "held off: %s", who);
        tell(name);
        Real c(62333952, 20);
        used(c, 3);
        put_in(c);
        page = true;
        run(2500);
        (who[0] == 'C' ? capOn : who[0] == 'F' ? cardBusy : dlOn) = true;
        const uint32_t gen = map_sd_gen();
        const int n = tasks;
        CHECK(!strcmp(info().busy, who) && has(say("yes"), "ERR sdfmt: not now: ") && !info().running, "%s", out.c_str());
        run(6000);
        CHECK(has(say(""), "ERR sdfmt: not now: ") && has(out, who), "%s", out.c_str());
        CHECK(map_sd_gen() == gen && tasks == n && s_files && !c.writes, "nobody's files touched");
    }
    for (int k = 0; k < 3; k++) {
        tell(k == 0 ? "no PSRAM" : k == 1 ? "no internal memory" : "no task");
        Real c(62333952, 21);
        used(c, 3);
        put_in(c);
        (k == 0 ? noPsram : k == 1 ? noInternal : noTask) = true;
        const std::string s = say("yes");
        CHECK(has(s, "ERR sdfmt: no memory free") && !info().running && info().last == SF_E_MEMORY && toast == "FORMAT FAILED: NO MEMORY FREE", "%s", s.c_str());
        CHECK(map_sd_in() == 2 && !c.writes && !s_taken, "in use as before");
        pull();
        run(100);
        map_sd_remount(), map_sd_ready();
        CHECK(has(say(""), "\"state\":\"unknown\"") && has(out, "ERR sdfmt: no memory free"), "%s", out.c_str());
    }
    tell("the end");
    if (taskThread.joinable()) taskThread.join();
    CHECK(mostAwake < 5000000, "no sleep for %.1f s", mostAwake / 1e6);
    FILE *f = argc > 1 ? fopen(argv[1], "w") : nullptr;
    if (f) fputs(lines.c_str(), f), fclose(f);
    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
