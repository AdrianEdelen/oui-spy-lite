/**
 * c5_boot_test.cpp - the C5 switching between its three images (lib/recon_shell/src/link_ota.h,
 * which the scanner and C5VRX share: BOOT, an update's END, the confirmation, the 3-minute
 * rollback), on a model of the two otadata entries as ESP-IDF and its bootloader keep them,
 * written from their source: the scanner's ESP-IDF 5.5.4 (a start always goes into the sector the
 * next start does not take, even one of the slot already there), C5VRX's 6.0.1 (a start of the
 * slot already there rewrites that entry), the confirmation (esp_ota_mark_app_valid_cancel_rollback)
 * marking the entry the NEXT start takes, the bootloader's rollback (a NEW start runs
 * PENDING_VERIFY; one still pending at the next start is ABORTED and the other entry starts; none
 * left: ota_0), the inactive entry erased by esp_ota_begin, and the power lost between any otadata
 * erase and its write. ESP-SDR (ota_2) never writes otadata and never confirms itself; its REBOOT
 * and a power cycle restart the C5.
 *
 * The bug it pins (2026-12-08: a Recon whose C5 came back in ESP-SDR after every restart until its
 * otadata was rewritten over USB): an image of ours on trial, asked for ESP-SDR among the first
 * packets it heard, wrote ESP-SDR's start and then confirmed the entry the next start takes,
 * ESP-SDR's; its own was ABORTED at the restart.
 *
 * Checks, with the scanner switching and with C5VRX: ESP-SDR started by BOOT runs on trial and
 * every way out of it (its REBOOT, the power) comes back to the image that started it; BOOT 2 among
 * the first packets of an image on trial (alone, after a QUERY in the same read, twice); BOOT 2
 * again before the restart writes nothing more; BOOT of the running slot takes back a switch on its
 * way and BOOT of another replaces it, neither leaving an ESP-SDR start behind; a query confirms an
 * image before it answers (pend 0; BEGIN works as the first packet); an image that never hears the
 * display goes back after 3 minutes; the bootloader starting the scanner in place of an ESP-SDR it
 * cannot load; updates (ESP-SDR's slot: on trial; C5VRX's: confirmed by the display); a build
 * without rollback refuses ESP-SDR. Then random walks (QUERY, BOOT, ESP-SDR's REBOOT, updates,
 * waits, power cycles, the power lost in otadata writes, 3 minutes alone), checked after every
 * step: no entry naming ESP-SDR is ever VALID or UNDEFINED; while ESP-SDR runs, a restart starts
 * one of ours; restarts alone start ESP-SDR once at most; and at the end the scanner is got back
 * and kept through power cycles. Built against link_ota.h before the fix (416bf43d), the race
 * checks and the walks fail.
 *
 * Then the display's side as the S3 runs it: lib/oui_mesh/src/c5_ota.cpp itself (c5_boot_s3.cpp,
 * built apart with test/host/stubs) driving this C5, a loop pass every 10 ms, the C5 deaf for its
 * first 250 ms after a restart: ESP-SDR asked for 0-2500 ms after a switch to C5VRX or the scanner,
 * after ESP-SDR's REBOOT, after an update of C5VRX, each run in a process of its own (the display
 * from power-on). With link_ota.h before the fix and c5_ota.cpp before it, these runs fail as the
 * Recon did (ESP-SDR asked for 550-700 ms after a switch: its entry VALID, back after every
 * restart); with the old link_ota.h and today's c5_ota.cpp, they pass.
 *
 *   built by run_tests.sh (three units); C5_BOOT_ONLY=display for the display's runs alone,
 *   C5_BOOT_VERBOSE=1 for the C5's and the display's own lines.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"

static int c5_say(const char *fmt, ...);
#define printf c5_say
#include "link_proto.h"
#define LINK_OTA_RECEIVER
#include "link_ota.h"
#undef printf

/* ------------------------------------------------------------------ checks */
static int g_fail, g_checks;
static const char *g_scn = "";
#define CHECK(cond, ...)                                          \
    do {                                                          \
        g_checks++;                                               \
        if (!(cond)) {                                            \
            g_fail++;                                             \
            if (g_fail < 60) {                                    \
                printf("FAIL %s: ", g_scn);                       \
                printf(__VA_ARGS__);                              \
                printf("\n");                                     \
            }                                                     \
        }                                                         \
    } while (0)

static char g_said[256];
static bool g_verbose;
static int g_rollback_says;                   /* "rolling back" lines */
static int c5_say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_said, sizeof(g_said), fmt, ap);
    va_end(ap);
    if (strstr(g_said, "rolling back")) g_rollback_says++;
    if (g_verbose) fputs(g_said, stdout);
    return n;
}

/* ------------------------------------------------------------------ flash */
#define NSLOT     3
#define SLOT_SIZE 0x4000u
#define IMG_SIZE  6000u                       /* each image; its last 4 bytes a sum the loader checks */
enum { ST_NEW = 0, ST_PEND = 1, ST_VALID = 2, ST_INVALID = 3, ST_ABORTED = 4 };
static const uint32_t ST_UNDEF = 0xFFFFFFFFu;
enum { VRX = 0, SCAN = 1, SDR = 2 };          /* the slots, and what each holds */
static const char *k_name[] = { "C5VRX", "the scanner", "ESP-SDR", "nothing" };

typedef struct { uint32_t seq; uint8_t label[20]; uint32_t state; uint32_t crc; } sel_t;   /* esp_ota_select_entry_t */
static_assert(sizeof(sel_t) == 32, "an otadata entry is 32 bytes");

static sel_t g_sec[2];                        /* the two otadata sectors' entries */
static uint8_t g_flash[NSLOT][SLOT_SIZE];
static esp_partition_t g_part[NSLOT] = {
    { ESP_PARTITION_TYPE_APP, (esp_partition_subtype_t)0x10, SLOT_SIZE, "ota_0" },
    { ESP_PARTITION_TYPE_APP, (esp_partition_subtype_t)0x11, SLOT_SIZE, "ota_1" },
    { ESP_PARTITION_TYPE_APP, (esp_partition_subtype_t)0x12, SLOT_SIZE, "ota_2" },
};
static long g_writes;                         /* otadata sector writes (each an erase, then the entry) */
static long g_cut_at = -1;                    /* the power goes between that write's erase and its entry */
static int g_cuts;
static bool g_app_rollback = true;            /* the images built with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE */
static jmp_buf *g_jmp;                        /* esp_restart() and the power going land here */

static uint32_t crc32_le(uint32_t init, const uint8_t *p, size_t n)   /* esp_rom_crc32_le (zlib's crc32) */
{
    uint32_t c = ~init;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
static uint32_t sel_crc(const sel_t *s) { return crc32_le(UINT32_MAX, (const uint8_t *)&s->seq, 4); }
static bool sel_invalid(const sel_t *s) { return s->seq == UINT32_MAX || s->state == ST_INVALID || s->state == ST_ABORTED; }
static bool sel_valid(const sel_t *s) { return !sel_invalid(s) && s->crc == sel_crc(s); }
static int sel_slot(const sel_t *s) { return (int)((s->seq - 1) % NSLOT); }
static bool sel_crc_ok(const sel_t *s) { return s->seq != UINT32_MAX && s->crc == sel_crc(s); }

/* bootloader_common_get_active_otadata: the higher seq of the valid ones */
static int select_active(const sel_t o[2])
{
    bool v0 = sel_valid(&o[0]), v1 = sel_valid(&o[1]);
    if (v0 && v1) return o[0].seq >= o[1].seq ? 0 : 1;
    return v0 ? 0 : v1 ? 1 : -1;
}

static void sector_write(int i, const sel_t *e)
{
    sel_t w = *e;
    memset(&g_sec[i], 0xff, sizeof(g_sec[i]));          /* erased */
    if (++g_writes == g_cut_at) {
        g_cut_at = -1;
        g_cuts++;
        longjmp(*g_jmp, 2);                              /* the power went: the entry never written */
    }
    g_sec[i] = w;
}
static void sector_erase(int i)
{
    memset(&g_sec[i], 0xff, sizeof(g_sec[i]));
    ++g_writes;
}

static uint32_t img_sum(const uint8_t *b)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < IMG_SIZE - 4; i++) s += b[i] * (i % 251u + 1u);
    return s;
}
static void make_image(uint8_t *b, int what, unsigned ver)
{
    static const char *project[] = { "c5vrx3", "arduino-lib-builder", "esp_sdr" };
    static const char *kind[] = { "reconvrx", "reconrid", NULL };
    memset(b, 0xff, SLOT_SIZE);
    uint32_t x = 2463534242u ^ (uint32_t)(what * 7919 + (int)ver);
    for (uint32_t i = 0; i < IMG_SIZE; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        b[i] = (uint8_t)x;
    }
    memset(b, 0, 256);
    b[0] = 0xE9;
    b[12] = 0x17;                             /* ESP32-C5 */
    b[13] = 0;
    snprintf((char *)b + 48, 32, "v%u", ver);
    snprintf((char *)b + 80, 32, "%s", project[what]);
    for (int i = 0; i < 32; i++) b[176 + i] = (uint8_t)(ver * 37u + (unsigned)what + (unsigned)i);
    if (kind[what]) {
        char m[40];
        snprintf(m, sizeof(m), "OUISPY-KIND=%s", kind[what]);
        memcpy(b + IMG_SIZE / 2, m, strlen(m) + 1);
    }
    link_ota_put32(b + IMG_SIZE - 4, img_sum(b));
}
static bool header_ok(int s) { return s >= 0 && g_flash[s][0] == 0xE9 && g_flash[s][12] == 0x17 && g_flash[s][13] == 0; }
static bool image_ok(int s) { return header_ok(s) && link_ota_get32(g_flash[s] + IMG_SIZE - 4) == img_sum(g_flash[s]); }
static int image_is(int s)                    /* what the slot's image is: VRX, SCAN, SDR, or 3 nothing */
{
    if (s < 0 || s >= NSLOT || !image_ok(s)) return 3;
    const uint8_t *m = g_flash[s] + IMG_SIZE / 2;
    if (!memcmp(m, "OUISPY-KIND=reconvrx", 20)) return VRX;
    if (!memcmp(m, "OUISPY-KIND=reconrid", 20)) return SCAN;
    return SDR;
}

/* ------------------------------------------------------------------ what runs */
static int g_run = -1, g_run_is = 3;          /* the slot running, and its image */
static int g_idf;                             /* the running image's ESP-IDF: 55 the scanner, 60 C5VRX */
static int64_t g_now;                         /* since this start */
static int64_t g_wall;                        /* the display's clock: on through the C5's restarts */
static void advance(int64_t us) { g_now += us; g_wall += us; }
static int g_starts, g_sdr_starts;
static bool g_paused;
static int g_wslot = -1;
static uint32_t g_wlen;

int64_t esp_timer_get_time(void) { return g_now; }
void esp_restart(void) { longjmp(*g_jmp, 1); }

static int slot_of(const esp_partition_t *p)
{
    for (int i = 0; i < NSLOT; i++)
        if (p == &g_part[i]) return i;
    return -1;
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t st, const char *l)
{
    (void)t; (void)l;
    int i = (int)st - 0x10;
    return i >= 0 && i < NSLOT ? &g_part[i] : NULL;
}

esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n)
{
    int s = slot_of(p);
    if (s < 0 || off + n > SLOT_SIZE) return ESP_FAIL;
    memcpy(dst, g_flash[s] + off, n);
    return ESP_OK;
}

const esp_partition_t *esp_ota_get_running_partition(void) { return g_run >= 0 ? &g_part[g_run] : NULL; }

const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start)
{
    if (!start) start = esp_ota_get_running_partition();
    const esp_partition_t *def = NULL;
    bool next = false;
    for (int i = 0; i < NSLOT; i++) {
        const esp_partition_t *p = &g_part[i];
        if (!def) def = p;
        if (p == start) next = true;
        else if (next) return p;
    }
    return def;
}

const esp_partition_t *esp_ota_get_boot_partition(void)
{
    if (sel_invalid(&g_sec[0]) && sel_invalid(&g_sec[1])) return &g_part[0];   /* no factory: the first OTA slot */
    int a = select_active(g_sec);
    return a >= 0 ? &g_part[sel_slot(&g_sec[a])] : &g_part[0];
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *st)
{
    int req = slot_of(p);
    if (req < 0 || !st) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < 2; i++) {                        /* the first entry naming the slot, CRC good */
        if (sel_slot(&g_sec[i]) == req && g_sec[i].crc == sel_crc(&g_sec[i])) {
            *st = (esp_ota_img_states_t)g_sec[i].state;
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

static esp_err_t rewrite_ota_seq(sel_t two[2], uint32_t seq, int sec)
{
    two[sec].seq = seq;
    two[sec].crc = sel_crc(&two[sec]);
    sector_write(sec, &two[sec]);
    return ESP_OK;
}

/* esp_rewrite_ota_data: 5.5.4 always writes the sector the next start does not take, with the
 * first seq at or past the active one's that names the slot (the same seq, for the slot already
 * there); 6.0.1 rewrites the active entry when it already names the slot. */
static esp_err_t rewrite_ota_data(int slot)
{
    sel_t o[2] = { g_sec[0], g_sec[1] };
    int a = select_active(o), next;
    uint32_t seq;
    if (a == -1) {
        next = 0;
        seq = (uint32_t)slot + 1;
    } else if (g_idf >= 60 && sel_slot(&o[a]) == slot) {
        next = a;
        seq = o[a].seq;
    } else {
        uint32_t base = (uint32_t)(slot + 1) % NSLOT, i = 0;
        while (o[a].seq > base + i * NSLOT) i++;
        next = (~a) & 1;
        seq = base + i * NSLOT;
    }
    o[next].state = g_app_rollback ? ST_NEW : ST_UNDEF;
    return rewrite_ota_seq(o, seq, next);
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    int s = slot_of(p);
    if (s < 0) return ESP_ERR_INVALID_ARG;
    if (!image_ok(s)) return ESP_ERR_OTA_VALIDATE_FAILED;
    return rewrite_ota_data(s);
}

esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *d)
{
    int s = slot_of(p);
    if (!header_ok(s)) return ESP_ERR_NOT_FOUND;
    memset(d, 0, sizeof(*d));
    memcpy(d->project_name, g_flash[s] + 80, 31);
    memcpy(d->version, g_flash[s] + 48, 31);
    memcpy(d->app_elf_sha256, g_flash[s] + 176, 32);
    strcpy(d->date, "Dec  8 2026");
    strcpy(d->time, "12:00:00");
    return ESP_OK;
}

static bool rollback_possible(void)           /* esp_ota_check_rollback_is_possible, no factory */
{
    int a = select_active(g_sec);
    if (a == -1) return false;
    int last = (~a) & 1;
    return sel_valid(&g_sec[last]) && image_ok(sel_slot(&g_sec[last]));
}

/* esp_ota_current_ota_is_workable: the ACTIVE entry, the one the next start takes */
static esp_err_t ota_is_workable(bool valid)
{
    sel_t o[2] = { g_sec[0], g_sec[1] };
    int a = select_active(o);
    if (a == -1) return ESP_FAIL;
    if (valid && o[a].state != ST_VALID) {
        o[a].state = ST_VALID;
        return rewrite_ota_seq(o, o[a].seq, a);
    }
    if (!valid) {
        if (!rollback_possible()) return ESP_ERR_OTA_ROLLBACK_FAILED;
        o[a].state = ST_INVALID;
        return rewrite_ota_seq(o, o[a].seq, a);
    }
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) { return ota_is_workable(true); }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void)
{
    esp_err_t r = ota_is_workable(false);
    if (r == ESP_OK) esp_restart();
    return r;
}

/* erase_last_boot_app_partition(true) */
esp_err_t esp_ota_invalidate_inactive_ota_data_slot(void)
{
    int a = select_active(g_sec);
    if (a == -1) return ESP_FAIL;
    int in = (~a) & 1;
    if (g_sec[in].seq == UINT32_MAX || g_sec[in].crc != sel_crc(&g_sec[in])) return ESP_FAIL;
    if (g_run < 0 || sel_slot(&g_sec[in]) == g_run) return ESP_FAIL;
    sector_erase(in);
    return ESP_OK;
}

esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h)
{
    int s = slot_of(p);
    if (s < 0 || !h) return ESP_ERR_INVALID_ARG;
    if (s == g_run) return ESP_ERR_OTA_PARTITION_CONFLICT;
    if (g_app_rollback) {
        esp_ota_img_states_t st;
        if (esp_ota_get_state_partition(&g_part[g_run], &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
            return ESP_ERR_OTA_ROLLBACK_INVALID_STATE;
    }
    memset(g_flash[s], 0xff, (size + 4095u) & ~4095u);
    advance(25000 * (int64_t)((size + 4095u) / 4096u));   /* erasing its span, 25 ms a sector (an image of ours: seconds) */
    if (g_app_rollback) esp_ota_invalidate_inactive_ota_data_slot();
    g_wslot = s;
    g_wlen = 0;
    *h = 1;
    return ESP_OK;
}

esp_err_t esp_ota_write(esp_ota_handle_t h, const void *d, size_t n)
{
    if (h != 1 || g_wslot < 0 || g_wlen + n > SLOT_SIZE) return ESP_FAIL;
    memcpy(g_flash[g_wslot] + g_wlen, d, n);
    g_wlen += (uint32_t)n;
    return ESP_OK;
}

esp_err_t esp_ota_end(esp_ota_handle_t h)
{
    if (h != 1 || g_wslot < 0) return ESP_ERR_INVALID_ARG;
    int s = g_wslot;
    g_wslot = -1;
    return image_ok(s) ? ESP_OK : ESP_ERR_OTA_VALIDATE_FAILED;
}

esp_err_t esp_ota_abort(esp_ota_handle_t h)
{
    (void)h;
    g_wslot = -1;
    return ESP_OK;
}

/* ------------------------------------------------------------------ the bootloader */
/* bootloader_utility_get_selected_boot_partition (rollback on, no factory, no anti-rollback), then
 * load_boot_image: the chosen slot, else back down to ota_0, else up; commit = written to otadata
 * (false: a forecast on a copy). */
static int set_actual(sel_t o[2], int i, bool initial, bool commit)
{
    if (initial) {                            /* both entries empty or broken: ota_seq set for the one started */
        sel_t e;
        memset(&e, 0xff, sizeof(e));
        e.seq = (uint32_t)i + 1;
        e.state = ST_VALID;
        e.crc = sel_crc(&e);
        o[0] = e;
        if (commit) sector_write(0, &e);
    }
    return i;
}

static int bootloader(sel_t o[2], bool commit)
{
    bool initial = false;
    int idx;
    for (int i = 0; i < 2; i++) {
        if (o[i].state == ST_PEND) {
            o[i].state = ST_ABORTED;
            if (commit) sector_write(i, &o[i]);
        }
    }
    if (sel_invalid(&o[0]) && sel_invalid(&o[1])) {
        idx = 0;
        if ((o[0].seq == UINT32_MAX || o[0].crc != sel_crc(&o[0])) && (o[1].seq == UINT32_MAX || o[1].crc != sel_crc(&o[1])))
            initial = true;
    } else {
        int a = select_active(o);
        if (a != -1) {
            idx = sel_slot(&o[a]);
            if (o[a].state == ST_NEW) {
                o[a].state = ST_PEND;
                if (commit) sector_write(a, &o[a]);
            }
        } else {
            idx = -1;                         /* "ota data partition invalid and no factory, will try all partitions" */
        }
    }
    for (int i = idx; i >= 0; i--)
        if (image_ok(i)) return set_actual(o, i, initial, commit);
    for (int i = idx + 1; i < NSLOT; i++)
        if (image_ok(i)) return set_actual(o, i, initial, commit);
    return -1;
}

static void c5_write(const uint8_t *pkt, int n);
static void c5_pause(bool on) { g_paused = on; }

static void c5_start(void)
{
    sel_t o[2] = { g_sec[0], g_sec[1] };
    g_run = -1;
    g_run_is = 3;
    g_now = 0;
    g_wslot = -1;
    int s = bootloader(o, true);
    g_run = s;
    g_run_is = image_is(s);
    g_starts++;
    if (g_run_is == SDR) g_sdr_starts++;
    g_idf = g_run_is == SCAN ? 55 : 60;
    g_paused = false;
    if (g_run_is == VRX || g_run_is == SCAN)
        link_ota_rx_init(c5_write, c5_pause, g_run_is == VRX ? "OUISPY-KIND=reconvrx" : "OUISPY-KIND=reconrid");
}

/* Anything the C5 does runs in here: a restart (esp_restart, ESP-SDR's REBOOT, the power) starts it
 * again from the bootloader, and the power may go in the middle of that too. */
typedef void (*op_fn)(const void *);
static void c5_run(op_fn fn, const void *arg)
{
    jmp_buf here;
    jmp_buf *outer = g_jmp;
    g_jmp = &here;
    if (setjmp(here) == 0) {
        fn(arg);
    } else {
        while (setjmp(here) != 0) {
        }
        c5_start();
    }
    g_jmp = outer;
}

static bool ours(void) { return g_run_is == VRX || g_run_is == SCAN; }

/* ------------------------------------------------------------------ the display's side */
static bool g_s3_on;                          /* the display's own c5_ota.cpp sends (c5_boot_s3.cpp) */
#define C5_START_US 250000                    /* a restart to the new image hearing the link */
void c5b_s3_answer(uint8_t a, uint8_t b, const uint8_t *p, int len);
static link_parser_t g_s3p;
static struct {
    int boots, statuses, acks;
    uint8_t boot_st, req, st;
    uint32_t boot_slot, next;
    char status[LINK_PAYLOAD_MAX + 1];
} g_ans;

static void on_answer(void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    (void)ctx;
    if (type != LINK_T_OTA_ACK) return;
    if (g_s3_on) c5b_s3_answer(a, b, p, len);
    if (a == LINK_OTA_QUERY) {
        if (len > 6 && !memcmp(p, "{\"s2\":", 6)) return;
        memcpy(g_ans.status, p, (size_t)len);
        g_ans.status[len] = 0;
        g_ans.statuses++;
        return;
    }
    if (a == LINK_OTA_BOOT) {
        g_ans.boots++;
        g_ans.boot_st = b;
        g_ans.boot_slot = len >= 4 ? link_ota_get32(p) : 0;
        return;
    }
    g_ans.acks++;
    g_ans.req = a;
    g_ans.st = b;
    g_ans.next = len >= 4 ? link_ota_get32(p) : 0;
}
static void c5_write(const uint8_t *pkt, int n) { link_parser_feed(&g_s3p, pkt, n, on_answer, NULL); }

typedef struct { uint8_t a, b; int len; uint8_t p[LINK_PAYLOAD_MAX]; } pkt_t;
typedef struct { int n; pkt_t pk[8]; } batch_t;

/* One read of the link: every packet in it handled, then the tick (link_poll, uart_link.c's rx_task). */
static void op_batch(const void *arg)
{
    const batch_t *bt = (const batch_t *)arg;
    if (!ours()) return;                      /* ESP-SDR: our packets are nothing to it */
    if (g_s3_on && g_now < C5_START_US) return;   /* still starting: lost */
    for (int i = 0; i < bt->n; i++) link_ota_rx_packet(bt->pk[i].a, bt->pk[i].b, bt->pk[i].p, bt->pk[i].len);
    advance(1000);                            /* a read and its handling */
    link_ota_rx_tick();
}
static void op_wait(const void *arg)          /* the loop ticks every 10 ms */
{
    int ms = *(const int *)arg;
    for (int t = 0; t < ms; t += 10) {
        advance(10000);
        if (ours()) link_ota_rx_tick();
    }
}
static void op_sdr_reboot(const void *arg)
{
    (void)arg;
    if (g_run_is == SDR) esp_restart();
}
static void op_power(const void *arg)
{
    (void)arg;
    esp_restart();
}

static void send(int n, const uint8_t *ab)    /* n packets (a, b) in one read */
{
    batch_t bt;
    memset(&bt, 0, sizeof(bt));
    bt.n = n;
    for (int i = 0; i < n; i++) {
        bt.pk[i].a = ab[2 * i];
        bt.pk[i].b = ab[2 * i + 1];
    }
    c5_run(op_batch, &bt);
}
static void query(void) { uint8_t ab[] = { LINK_OTA_QUERY, 0 }; send(1, ab); }
static void boot(int slot) { uint8_t ab[] = { LINK_OTA_BOOT, (uint8_t)slot }; send(1, ab); }
static void wait_ms(int ms) { c5_run(op_wait, &ms); }
static void sdr_reboot(void) { c5_run(op_sdr_reboot, NULL); }
static void power_cycle(void) { c5_run(op_power, NULL); }

/* An update as c5_ota.cpp sends it: BEGIN (b = slot + 1), each block's DATA, END. The END's
 * status, or -1 if the C5 stopped answering on the way. */
static int update(int slot, int what, unsigned ver)
{
    static uint8_t img[SLOT_SIZE];
    make_image(img, what, ver);
    uint8_t sha[32];
    link_sha256_t c;
    link_sha256_init(&c);
    link_sha256_update(&c, img, IMG_SIZE);
    link_sha256_finish(&c, sha);
    batch_t bt;
    memset(&bt, 0, sizeof(bt));
    bt.n = 1;
    bt.pk[0].a = LINK_OTA_BEGIN;
    bt.pk[0].b = (uint8_t)(slot + 1);
    link_ota_put32(bt.pk[0].p, IMG_SIZE);
    memcpy(bt.pk[0].p + 4, sha, 32);
    bt.pk[0].len = 36;
    int acks = g_ans.acks;
    c5_run(op_batch, &bt);
    if (g_ans.acks == acks || g_ans.req != LINK_OTA_BEGIN) return -1;
    if (g_ans.st != LINK_OTA_S_OK) return g_ans.st;
    for (uint32_t off = 0; off < IMG_SIZE;) {
        uint32_t end = (off / LINK_OTA_BLOCK + 1) * LINK_OTA_BLOCK;
        if (end > IMG_SIZE) end = IMG_SIZE;
        acks = g_ans.acks;
        while (off < end) {
            uint32_t n = end - off < LINK_OTA_DATA ? end - off : LINK_OTA_DATA;
            bt.pk[0].a = LINK_OTA_DATA_PKT;
            bt.pk[0].b = 0;
            link_ota_put32(bt.pk[0].p, off);
            memcpy(bt.pk[0].p + 4, img + off, n);
            bt.pk[0].len = (int)(4 + n);
            c5_run(op_batch, &bt);
            off += n;
        }
        if (g_ans.acks == acks || g_ans.req != LINK_OTA_DATA_PKT || g_ans.st != LINK_OTA_S_OK || g_ans.next != end) return -1;
    }
    bt.pk[0].a = LINK_OTA_END;
    bt.pk[0].len = 0;
    acks = g_ans.acks;
    c5_run(op_batch, &bt);
    if (g_ans.acks == acks || g_ans.req != LINK_OTA_END) return -1;
    return g_ans.st;
}

/* ------------------------------------------------------------------ what to look at */
static int entry_state(int slot)              /* as esp_ota_get_state_partition reads it; -2 none */
{
    esp_ota_img_states_t st;
    return esp_ota_get_state_partition(&g_part[slot], &st) == ESP_OK ? (int)st : -2;
}
static void forecast(int out[], int n)        /* the starts that restarts alone make, nothing confirmed */
{
    sel_t o[2] = { g_sec[0], g_sec[1] };
    for (int i = 0; i < n; i++) out[i] = bootloader(o, false);
}
static int next_start(void)
{
    int s;
    forecast(&s, 1);
    return s;
}
static int sdr_entries(void)                  /* entries that could start ESP-SDR */
{
    int n = 0;
    for (int i = 0; i < 2; i++)
        if (sel_valid(&g_sec[i]) && image_is(sel_slot(&g_sec[i])) == SDR) n++;
    return n;
}

/* After every step: never an ESP-SDR start for good, never ESP-SDR twice from restarts alone. */
static void inv(const char *where)
{
    for (int i = 0; i < 2; i++) {
        const sel_t *e = &g_sec[i];
        if (!sel_crc_ok(e) || image_is(sel_slot(e)) != SDR) continue;
        CHECK(e->state != ST_VALID && e->state != ST_UNDEF, "%s: otadata[%d] starts ESP-SDR for good (seq %u, state %u)",
              where, i, (unsigned)e->seq, (unsigned)e->state);
    }
    int f[4];
    forecast(f, 4);
    int sdr = 0;
    for (int i = 0; i < 4; i++) sdr += image_is(f[i]) == SDR;
    CHECK(!(g_run_is == SDR && image_is(f[0]) == SDR), "%s: ESP-SDR runs, and a restart starts it again", where);
    CHECK(sdr <= 1, "%s: restarts alone would start ESP-SDR %d times (next %s, %s)", where, sdr, k_name[image_is(f[0])],
          k_name[image_is(f[1])]);
}

static void fresh(void)                       /* a Recon as the Seeed flasher leaves it */
{
    make_image(g_flash[VRX], VRX, 1);
    make_image(g_flash[SCAN], SCAN, 1);
    make_image(g_flash[SDR], SDR, 1);
    memset(g_sec, 0xff, sizeof(g_sec));
    g_sec[0].seq = 44;                        /* seeed-flash/images/c5/otadata.bin: the scanner, VALID */
    g_sec[0].state = ST_VALID;
    g_sec[0].crc = sel_crc(&g_sec[0]);
    g_app_rollback = true;
    g_cut_at = -1;
    g_starts = g_sdr_starts = 0;
    link_parser_init(&g_s3p);
    memset(&g_ans, 0, sizeof(g_ans));
    power_cycle();
}

static const char *running(void) { return k_name[g_run_is]; }

/* The S3 switching the C5 to `to` from what runs, and the new image confirming on its first query. */
static void switch_to(int to)
{
    query();
    boot(to);
    wait_ms(400);
    if (to != SDR) query();
}

/* ------------------------------------------------------------------ scenarios */
static void sdr_and_back(int from)
{
    static const char *n[] = { "from C5VRX: ESP-SDR on trial, back to C5VRX every way",
                               "from the scanner: ESP-SDR on trial, back to the scanner every way" };
    g_scn = n[from];
    for (int way = 0; way < 2; way++) {
        fresh();
        if (from == VRX) switch_to(VRX);
        CHECK(g_run_is == from, "runs %s", running());
        inv("before");
        switch_to(SDR);
        CHECK(g_run_is == SDR, "BOOT 2: runs %s", running());
        CHECK(entry_state(SDR) == ST_PEND, "ESP-SDR's entry %d, not PENDING_VERIFY", entry_state(SDR));
        CHECK(entry_state(from) == ST_VALID, "%s's entry %d, not VALID", k_name[from], entry_state(from));
        CHECK(next_start() == from, "a restart would start %s", k_name[image_is(next_start())]);
        inv("ESP-SDR running");
        if (way == 0) sdr_reboot();
        else power_cycle();
        CHECK(g_run_is == from, "%s: runs %s", way ? "power cycle" : "REBOOT", running());
        CHECK(entry_state(SDR) == ST_ABORTED, "ESP-SDR's entry %d after it, not ABORTED", entry_state(SDR));
        inv("after");
        switch_to(SDR);                       /* and again */
        CHECK(g_run_is == SDR, "BOOT 2 again: runs %s", running());
        power_cycle();
        power_cycle();
        CHECK(g_run_is == from, "two power cycles: runs %s", running());
        inv("again");
    }
}

/* An image of ours on trial (switched to), whose first read of the link holds BOOT 2. */
static void race(int img, int variant)
{
    static char name[160];
    static const char *how[] = { "QUERY + BOOT 2 in its first read", "BOOT 2 as its first packet",
                                 "BOOT 2 twice in its first read", "BOOT 2 + QUERY in its first read" };
    snprintf(name, sizeof(name), "%s on trial, %s: ESP-SDR on trial, %s kept", k_name[img], how[variant], k_name[img]);
    g_scn = name;
    fresh();
    int other = img == SCAN ? VRX : SCAN;
    if (other != SCAN) switch_to(other);
    query();
    boot(img);
    wait_ms(400);
    CHECK(g_run_is == img && entry_state(img) == ST_PEND, "runs %s, its entry %d (want %s on trial)", running(),
          entry_state(img), k_name[img]);
    static const uint8_t v0[] = { LINK_OTA_QUERY, 0, LINK_OTA_BOOT, SDR };
    static const uint8_t v1[] = { LINK_OTA_BOOT, SDR };
    static const uint8_t v2[] = { LINK_OTA_BOOT, SDR, LINK_OTA_BOOT, SDR };
    static const uint8_t v3[] = { LINK_OTA_BOOT, SDR, LINK_OTA_QUERY, 0 };
    const uint8_t *ab[] = { v0, v1, v2, v3 };
    int n[] = { 2, 1, 2, 2 };
    int boots = g_ans.boots;
    send(n[variant], ab[variant]);
    CHECK(g_ans.boots > boots && g_ans.boot_st == LINK_OTA_S_OK, "BOOT 2 answered %u", g_ans.boot_st);
    if (variant == 0 || variant == 3) CHECK(strstr(g_ans.status, "\"pend\":0") != NULL, "its status: %s", g_ans.status);
    CHECK(entry_state(img) == ST_VALID, "%s's own entry %d, not VALID (confirmed before the switch)", k_name[img],
          entry_state(img));
    CHECK(entry_state(SDR) == ST_NEW, "ESP-SDR's entry %d, not NEW", entry_state(SDR));
    CHECK(sdr_entries() == 1, "%d entries start ESP-SDR", sdr_entries());
    inv("switch written");
    wait_ms(400);
    CHECK(g_run_is == SDR, "runs %s, not ESP-SDR", running());
    inv("ESP-SDR running");
    if (variant & 1) sdr_reboot();
    else power_cycle();
    CHECK(g_run_is == img, "after ESP-SDR: runs %s, not %s", running(), k_name[img]);
    power_cycle();
    CHECK(g_run_is == img, "power cycled again: runs %s", running());
    inv("after");
}

static void repeat_before_restart(int img)
{
    g_scn = img == SCAN ? "the scanner: BOOT 2 again before the restart writes nothing more"
                        : "C5VRX: BOOT 2 again before the restart writes nothing more";
    fresh();
    if (img == VRX) switch_to(VRX);
    query();
    boot(SDR);
    long w = g_writes;
    int boots = g_ans.boots;
    boot(SDR);
    CHECK(g_ans.boots == boots + 1 && g_ans.boot_st == LINK_OTA_S_OK && g_ans.boot_slot == SDR, "the repeat answered %u",
          g_ans.boot_st);
    CHECK(g_writes == w, "the repeat wrote otadata %ld times", g_writes - w);
    CHECK(sdr_entries() == 1, "%d entries start ESP-SDR", sdr_entries());
    inv("repeat");
    wait_ms(400);
    CHECK(g_run_is == SDR, "runs %s", running());
    power_cycle();
    CHECK(g_run_is == img, "power cycled out of ESP-SDR: runs %s", running());
}

static void take_back(int img)
{
    g_scn = img == SCAN ? "the scanner: BOOT 1 takes back a switch to ESP-SDR on its way"
                        : "C5VRX: BOOT 0 takes back a switch to ESP-SDR on its way";
    fresh();
    if (img == VRX) switch_to(VRX);
    query();
    int starts = g_starts;
    boot(SDR);
    boot(img);
    CHECK(g_ans.boot_st == LINK_OTA_S_OK && g_ans.boot_slot == (uint32_t)img, "BOOT %d answered %u", img, g_ans.boot_st);
    CHECK(strstr(g_said, "staying on") != NULL, "it said: %s", g_said);
    CHECK(sdr_entries() == 0, "%d entries still start ESP-SDR", sdr_entries());
    CHECK(entry_state(img) == ST_VALID && next_start() == img, "its entry %d, next %s", entry_state(img),
          k_name[image_is(next_start())]);
    CHECK(!g_paused, "still paused");
    wait_ms(2000);
    CHECK(g_starts == starts && g_run_is == img, "restarted: runs %s", running());
    inv("taken back");
    power_cycle();
    CHECK(g_run_is == img, "power cycled: runs %s", running());
    CHECK(g_sdr_starts == 0, "ESP-SDR started %d times", g_sdr_starts);
}

static void replaced()
{
    g_scn = "the scanner: BOOT 0 replaces a switch to ESP-SDR on its way, and ESP-SDR never starts";
    fresh();
    query();
    boot(SDR);
    boot(VRX);
    CHECK(g_ans.boot_st == LINK_OTA_S_OK && g_ans.boot_slot == VRX, "BOOT 0 answered %u", g_ans.boot_st);
    CHECK(sdr_entries() == 0, "%d entries still start ESP-SDR", sdr_entries());
    inv("replaced");
    wait_ms(400);
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_PEND, "runs %s, its entry %d", running(), entry_state(VRX));
    power_cycle();                            /* C5VRX never heard the display: rolled back at the start */
    CHECK(g_run_is == SCAN, "C5VRX's trial failed: runs %s, not the scanner", running());
    power_cycle();
    power_cycle();
    CHECK(g_run_is == SCAN && g_sdr_starts == 0, "runs %s, ESP-SDR started %d times", running(), g_sdr_starts);
}

static void confirm_first()
{
    g_scn = "an image on trial is confirmed by its first packet: pend 0, BEGIN works first";
    fresh();
    query();
    boot(VRX);
    wait_ms(400);
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_PEND, "runs %s, its entry %d", running(), entry_state(VRX));
    query();
    CHECK(strstr(g_ans.status, "\"run\":0,\"pend\":0") != NULL, "status: %s", g_ans.status);
    CHECK(entry_state(VRX) == ST_VALID, "its entry %d after one query", entry_state(VRX));
    boot(SCAN);                               /* and back: the scanner on trial, an update its first packet */
    wait_ms(400);
    CHECK(g_run_is == SCAN && entry_state(SCAN) == ST_PEND, "runs %s, its entry %d", running(), entry_state(SCAN));
    int st = update(VRX, VRX, 2);
    CHECK(st == LINK_OTA_S_OK, "an update as the first packets after the switch: %d", st);
    CHECK(entry_state(SCAN) == ST_VALID || g_run_is == VRX, "the scanner's entry %d", entry_state(SCAN));
    wait_ms(1000);
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_PEND, "the new C5VRX: runs %s, its entry %d", running(),
          entry_state(VRX));
    query();
    CHECK(entry_state(VRX) == ST_VALID, "the new C5VRX confirmed: %d", entry_state(VRX));
    power_cycle();
    CHECK(g_run_is == VRX, "power cycled: runs %s", running());
    inv("updated");
}

static void never_heard()
{
    g_scn = "an image that never hears the display goes back after 3 minutes";
    fresh();
    query();
    boot(VRX);
    wait_ms(400);
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_PEND, "runs %s, its entry %d", running(), entry_state(VRX));
    wait_ms(179000);
    CHECK(g_run_is == VRX, "gone at 179 s: runs %s", running());
    wait_ms(2000);
    CHECK(g_run_is == SCAN, "after 3 minutes alone: runs %s, not the scanner", running());
    CHECK(entry_state(VRX) == ST_INVALID, "C5VRX's entry %d, not INVALID", entry_state(VRX));
    inv("rolled back");
}

static void nowhere_to_go_back()
{
    g_scn = "an image on trial with nothing to go back to, 3 minutes alone: kept, then confirmed by the display";
    fresh();
    query();
    boot(VRX);
    wait_ms(400);
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_PEND, "runs %s, its entry %d", running(), entry_state(VRX));
    g_flash[SCAN][IMG_SIZE / 2] ^= 0x5a;      /* the scanner's image gone bad: no rollback possible */
    g_rollback_says = 0;
    wait_ms(185000);
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_PEND, "3 minutes alone: runs %s, its entry %d", running(),
          entry_state(VRX));
    CHECK(g_rollback_says == 1, "\"rolling back\" said %d times, not once", g_rollback_says);
    query();
    CHECK(strstr(g_ans.status, "\"run\":0,\"pend\":0") != NULL, "status: %s", g_ans.status);
    CHECK(entry_state(VRX) == ST_VALID, "the display heard: its entry %d, not VALID", entry_state(VRX));
    power_cycle();
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_VALID, "power cycled: runs %s, its entry %d", running(),
          entry_state(VRX));
    inv("kept");
}

static void sdr_unloadable()
{
    g_scn = "ESP-SDR's image broken after its switch: the scanner starts, and switches on";
    fresh();
    query();
    boot(SDR);
    g_flash[SDR][IMG_SIZE / 3] ^= 0x5a;       /* its flash gone bad */
    wait_ms(400);
    CHECK(g_run_is == SCAN, "runs %s, not the scanner (the loader's fallback)", running());
    query();
    boot(VRX);
    CHECK(g_ans.boot_st == LINK_OTA_S_OK, "BOOT 0 answered %u", g_ans.boot_st);
    wait_ms(400);
    query();
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_VALID, "runs %s, its entry %d", running(), entry_state(VRX));
    power_cycle();
    CHECK(g_run_is == VRX, "power cycled: runs %s", running());
    boot(SDR);
    CHECK(g_ans.boot_st == LINK_OTA_S_SLOT && g_run_is == VRX, "BOOT 2 to a broken image answered %u", g_ans.boot_st);
}

static void updates()
{
    g_scn = "an update of ESP-SDR's slot starts it on trial; one of C5VRX's is confirmed by the display";
    fresh();
    query();
    int st = update(SDR, SDR, 2);
    CHECK(st == LINK_OTA_S_OK, "ESP-SDR's update: %d", st);
    wait_ms(1000);
    CHECK(g_run_is == SDR && entry_state(SDR) == ST_PEND, "runs %s, ESP-SDR's entry %d", running(), entry_state(SDR));
    inv("new ESP-SDR");
    sdr_reboot();
    CHECK(g_run_is == SCAN, "after ESP-SDR's REBOOT: runs %s", running());
    query();
    st = update(VRX, VRX, 3);
    CHECK(st == LINK_OTA_S_OK, "C5VRX's update: %d", st);
    wait_ms(1000);
    query();
    CHECK(g_run_is == VRX && entry_state(VRX) == ST_VALID, "runs %s, its entry %d", running(), entry_state(VRX));
    switch_to(SDR);
    CHECK(g_run_is == SDR, "BOOT 2 from the new C5VRX: runs %s", running());
    power_cycle();
    CHECK(g_run_is == VRX, "back: runs %s", running());
}

static void no_rollback_build()
{
    g_scn = "a build without rollback (its starts never on trial) refuses ESP-SDR";
    fresh();
    g_app_rollback = false;
    query();
    boot(SDR);
    CHECK(g_ans.boot_st == LINK_OTA_S_BOOT, "BOOT 2 answered %u, not S_BOOT", g_ans.boot_st);
    CHECK(sdr_entries() == 0 && next_start() == SCAN, "%d entries start ESP-SDR, next %s", sdr_entries(),
          k_name[image_is(next_start())]);
    wait_ms(1000);
    power_cycle();
    CHECK(g_run_is == SCAN && g_sdr_starts == 0, "runs %s, ESP-SDR started %d times", running(), g_sdr_starts);
    boot(VRX);                                /* our own images still switch */
    wait_ms(400);
    query();
    CHECK(g_run_is == VRX, "BOOT 0: runs %s", running());
    g_app_rollback = true;
}

/* ------------------------------------------------------------------ random walks */
/* The display getting the scanner back: ESP-SDR's REBOOT, the scanner's image sent again if an update
 * cut short left its slot empty, BOOT 1. */
static bool get_scanner_back(void)
{
    for (int i = 0; i < 10; i++) {
        if (g_run_is == SDR) {
            sdr_reboot();
            continue;
        }
        if (g_run < 0) return false;
        query();
        if (image_is(SCAN) != SCAN && g_run != SCAN) {
            update(SCAN, SCAN, 99);
            wait_ms(1000);
            continue;
        }
        if (g_run_is == SCAN && entry_state(SCAN) == ST_VALID && next_start() == SCAN) return true;
        boot(SCAN);
        wait_ms(500);
    }
    return false;
}

static void otadata_line(char *out, size_t n)
{
    size_t o = 0;
    for (int i = 0; i < 2 && o < n; i++) {
        const sel_t *e = &g_sec[i];
        if (e->seq == UINT32_MAX) o += (size_t)snprintf(out + o, n - o, " [%d] empty", i);
        else
            o += (size_t)snprintf(out + o, n - o, " [%d] seq %u %s state %d%s", i, (unsigned)e->seq,
                                  k_name[image_is(sel_slot(e))], (int)e->state, sel_crc_ok(e) ? "" : " (bad CRC)");
    }
}

#define TRACE_N 16
static char g_trace[TRACE_N][160];
static int g_trace_n;
static void trace(const char *fmt, ...)
{
    char *t = g_trace[g_trace_n++ % TRACE_N];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, 100, fmt, ap);
    va_end(ap);
    char ota[120];
    otadata_line(ota, sizeof(ota));
    snprintf(t + n, 160 - (size_t)n, " -> runs %s;%s", k_name[g_run_is], ota);
}

static void walk(unsigned seed, int steps, bool cuts)
{
    static char name[96];
    snprintf(name, sizeof(name), "random walk, seed %u%s", seed, cuts ? ", the power lost in otadata writes" : "");
    g_scn = name;
    srand(seed);
    fresh();
    unsigned ver = 10;
    int fail0 = g_fail;
    g_trace_n = 0;
    for (int k = 0; k < steps && g_fail - fail0 < 3; k++) {
        char cut[24] = "";
        if (cuts && rand() % 20 == 0) {
            g_cut_at = g_writes + 1 + rand() % 3;
            snprintf(cut, sizeof(cut), " (power cut armed)");
        }
        int cuts0 = g_cuts;
        int r = rand() % 100;
        if (r < 14) {
            query();
            trace("%d QUERY%s", k, cut);
        } else if (r < 32) {
            int slot = rand() % NSLOT;
            boot(slot);
            trace("%d BOOT %d%s", k, slot, cut);
        } else if (r < 48) {
            uint8_t ab[6];
            int n = 2 + rand() % 2;
            char what[40] = "";
            for (int i = 0; i < n; i++) {
                bool q = rand() % 3 == 0;
                ab[2 * i] = q ? LINK_OTA_QUERY : LINK_OTA_BOOT;
                ab[2 * i + 1] = q ? 0 : (uint8_t)(rand() % NSLOT);
                size_t l = strlen(what);
                snprintf(what + l, sizeof(what) - l, q ? " QUERY" : " BOOT %d", ab[2 * i + 1]);
            }
            send(n, ab);
            trace("%d read:%s%s", k, what, cut);
        } else if (r < 68) {
            int ms = rand() % 400;
            wait_ms(ms);
            trace("%d wait %d ms%s", k, ms, cut);
        } else if (r < 78) {
            sdr_reboot();
            trace("%d ESP-SDR REBOOT%s", k, cut);
        } else if (r < 86) {
            power_cycle();
            trace("%d power cycle%s", k, cut);
        } else if (r < 88) {
            wait_ms(181000);                  /* nothing from the display for 3 minutes */
            trace("%d 3 minutes alone%s", k, cut);
        } else if (r < 93) {
            if (ours()) {
                int slot = rand() % NSLOT;
                if (slot != g_run) {
                    int st = update(slot, slot, ver++);
                    trace("%d update of slot %d: %d%s", k, slot, st, cut);
                }
            }
        } else {
            wait_ms(10);
            trace("%d wait 10 ms%s", k, cut);
        }
        if (g_cuts != cuts0) trace("%d   (the power went)", k);
        char where[64];
        snprintf(where, sizeof(where), "step %d", k);
        int f = g_fail;
        inv(where);
        if (g_fail > f && f == fail0) {
            printf("  the walk's last steps:\n");
            for (int i = g_trace_n > TRACE_N ? g_trace_n - TRACE_N : 0; i < g_trace_n; i++)
                printf("    %s\n", g_trace[i % TRACE_N]);
        }
    }
    g_cut_at = -1;
    CHECK(get_scanner_back(), "the scanner not got back: runs %s, the scanner's slot holds %s, BOOT 1 answered %u",
          running(), k_name[image_is(SCAN)], g_ans.boot_st);
    for (int i = 0; i < 3; i++) {
        power_cycle();
        query();
        CHECK(g_run_is == SCAN && entry_state(SCAN) == ST_VALID, "power cycle %d after: runs %s, its entry %d", i,
              running(), entry_state(SCAN));
    }
}

/* ------------------------------------------------------------------ the display's c5_ota.cpp */
/* lib/oui_mesh/src/c5_ota.cpp itself (c5_boot_s3.cpp), its loop a pass every 10 ms, what it sends
 * read by the C5 in one go, the C5's answers its shell_link_ota_ack; packets the C5 gets while it
 * starts (C5_START_US) are lost. Each run in a process of its own, so the display starts with the
 * Recon (c5_ota.cpp from power-on); a power cycle restarts both, so after one the display is not used
 * again in that run. */
void c5b_s3_tick(void);
void c5b_s3_boot(int slot);
int c5b_s3_pending(void);
int c5b_s3_done_slot(void);
uint32_t c5b_s3_done_age(void);
const char *c5b_s3_error(void);
bool c5b_s3_update(const uint8_t *img, uint32_t size, char *err, size_t n);
int c5b_s3_phase(void);

static struct { int n; pkt_t pk[64]; } g_s3q;   /* what c5_ota.cpp sent (a block's DATA in one pass), for the C5 */
static char g_s3_line[256];
static size_t g_s3_len;
static int g_s3_errs;                         /* its "ERR c5boot" lines */

uint32_t c5b_s3_ms(void) { return (uint32_t)(g_wall / 1000); }
void c5b_s3_send(uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    if (type != LINK_T_OTA) return;
    if (g_s3q.n >= (int)(sizeof(g_s3q.pk) / sizeof(g_s3q.pk[0]))) {
        CHECK(false, "the display sent %d packets in one pass", g_s3q.n + 1);
        return;
    }
    pkt_t *k = &g_s3q.pk[g_s3q.n++];
    k->a = a;
    k->b = b;
    k->len = len > 0 ? len : 0;
    if (len > 0) memcpy(k->p, p, (size_t)len);
}
void c5b_s3_line(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '\n' && g_s3_len < sizeof(g_s3_line) - 1) {
            g_s3_line[g_s3_len++] = s[i];
            continue;
        }
        if (s[i] != '\n') continue;
        g_s3_line[g_s3_len] = 0;
        if (strstr(g_s3_line, "ERR c5boot")) g_s3_errs++;
        if (g_verbose) fprintf(stdout, "  S3: %s\n", g_s3_line);
        g_s3_len = 0;
    }
}

static void s3_loop(int ms)
{
    for (int t = 0; t < ms; t += 10) {
        c5b_s3_tick();
        static pkt_t sent[64];
        int n = g_s3q.n;
        memcpy(sent, g_s3q.pk, sizeof(pkt_t) * (size_t)n);
        g_s3q.n = 0;
        for (int i = 0; i < n; i += 8) {      /* the C5 reads up to 8 at a time */
            static batch_t bt;
            bt.n = n - i < 8 ? n - i : 8;
            memcpy(bt.pk, sent + i, sizeof(pkt_t) * (size_t)bt.n);
            c5_run(op_batch, &bt);
        }
        int w = 10;
        c5_run(op_wait, &w);
    }
}

/* The display switching the C5 (c5OtaBootAuto), waited on as sdr_link waits: until the C5 confirmed
 * it, or the asking stopped. The ms it took, -1 not confirmed. */
static int s3_switch(int slot)
{
    uint32_t t0 = c5b_s3_ms();
    c5b_s3_boot(slot);
    for (int t = 0; t < 8000; t += 10) {
        s3_loop(10);
        uint32_t in = c5b_s3_ms() - t0;
        if (c5b_s3_done_slot() == slot && c5b_s3_done_age() <= in + 1) return (int)(in - c5b_s3_done_age());
        if (c5b_s3_pending() < 0) return -1;
    }
    return -1;
}

static void s3_run(void (*fn)(int), int arg)
{
    fflush(stdout);
    int fd[2];
    if (pipe(fd) != 0) {
        CHECK(false, "pipe");
        return;
    }
    pid_t pid = fork();
    if (pid < 0) {
        CHECK(false, "fork");
        return;
    }
    if (pid == 0) {
        close(fd[0]);
        g_s3_on = true;
        fn(arg);
        int r[2] = { g_checks, g_fail };
        fflush(stdout);
        _exit(write(fd[1], r, sizeof(r)) == (ssize_t)sizeof(r) ? 0 : 3);
    }
    close(fd[1]);
    int r[2] = { -1, -1 };
    ssize_t got = read(fd[0], r, sizeof(r));
    close(fd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (got == (ssize_t)sizeof(r) && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        g_checks = r[0];
        g_fail = r[1];
    } else {
        CHECK(false, "the display's run died (status %d)", status);
    }
}

/* ESP-SDR asked for (by the display) while the image that starts it may be fresh: checked as the
 * bug's way showed it. img: what ESP-SDR is asked for from. */
static void s3_check_sdr(int img, int asked_ms, bool reboot)
{
    CHECK(asked_ms >= 0, "the switch to ESP-SDR not confirmed: %s", c5b_s3_error());
    CHECK(asked_ms < 3000, "the switch to ESP-SDR took %d ms", asked_ms);
    s3_loop(1000);
    CHECK(g_run_is == SDR, "runs %s, not ESP-SDR", running());
    CHECK(entry_state(SDR) == ST_PEND, "ESP-SDR's entry %d, not on trial", entry_state(SDR));
    CHECK(entry_state(img) == ST_VALID, "%s's own entry %d, not VALID (it started ESP-SDR)", k_name[img], entry_state(img));
    inv("ESP-SDR runs");
    if (reboot) sdr_reboot();
    else power_cycle();
    CHECK(g_run_is == img, "%s: runs %s, not %s", reboot ? "its REBOOT" : "the power cycled", running(), k_name[img]);
    power_cycle();
    CHECK(g_run_is == img, "the power cycled again: runs %s", running());
    inv("back");
}

static const int k_s3_delay[] = { 0, 100, 250, 300, 400, 550, 700, 900, 1300, 2500 };
#define S3_DELAYS ((int)(sizeof(k_s3_delay) / sizeof(k_s3_delay[0])))

/* The display switches the C5 to img (it starts on trial) and asks for ESP-SDR d ms after the
 * switch was confirmed: an SDR screen opened right after leaving FPV, say. */
static void s3_sdr_after_switch(int arg)
{
    int img = arg / 100, i = arg % 100, d = k_s3_delay[i];
    static char name[160];
    snprintf(name, sizeof(name), "the display: %s just switched to, ESP-SDR asked for %d ms after", k_name[img], d);
    g_scn = name;
    fresh();
    s3_loop(3000);
    CHECK(g_run_is == SCAN, "a fresh Recon runs %s", running());
    if (img == SCAN) {                        /* the scanner on trial: switched to from C5VRX */
        CHECK(s3_switch(VRX) >= 0, "to C5VRX: %s", c5b_s3_error());
        s3_loop(4000);
    }
    CHECK(s3_switch(img) >= 0, "to %s: %s", k_name[img], c5b_s3_error());
    s3_loop(d);
    s3_check_sdr(img, s3_switch(SDR), i & 1);
    CHECK(g_s3_errs == 0, "%d ERR c5boot lines", g_s3_errs);
}

/* ESP-SDR, its REBOOT back to the scanner, and ESP-SDR asked for again d ms after. */
static void s3_sdr_again(int i)
{
    int d = k_s3_delay[i];
    static char name[160];
    snprintf(name, sizeof(name), "the display: ESP-SDR, its REBOOT, ESP-SDR asked for again %d ms after", d);
    g_scn = name;
    fresh();
    s3_loop(3000);
    CHECK(s3_switch(SDR) >= 0, "to ESP-SDR: %s", c5b_s3_error());
    s3_loop(1000);
    CHECK(g_run_is == SDR, "runs %s, not ESP-SDR", running());
    sdr_reboot();
    CHECK(g_run_is == SCAN, "its REBOOT: runs %s", running());
    s3_loop(d);
    s3_check_sdr(SCAN, s3_switch(SDR), i & 1);
}

/* C5VRX updated by the display (it restarts into the new image, on trial), ESP-SDR asked for d ms
 * after the update was done. */
static void s3_sdr_after_update(int i)
{
    int d = k_s3_delay[i];
    static char name[160];
    snprintf(name, sizeof(name), "the display: C5VRX just updated, ESP-SDR asked for %d ms after", d);
    g_scn = name;
    fresh();
    s3_loop(3000);
    CHECK(s3_switch(VRX) >= 0, "to C5VRX: %s", c5b_s3_error());
    s3_loop(3000);
    CHECK(s3_switch(SCAN) >= 0, "back to the scanner: %s", c5b_s3_error());
    s3_loop(3000);
    static uint8_t img[SLOT_SIZE];
    make_image(img, VRX, 7);
    char err[96] = "";
    CHECK(c5b_s3_update(img, IMG_SIZE, err, sizeof(err)), "the update refused: %s", err);
    int ph = 0;
    for (int t = 0; t < 60000 && (ph = c5b_s3_phase()) != 4 && ph != 5; t += 10) s3_loop(10);
    CHECK(ph == 4, "the update ended in phase %d", ph);
    CHECK(image_is(VRX) == VRX && g_flash[VRX][48] == 'v' && g_flash[VRX][49] == '7', "C5VRX's slot not the new image");
    s3_loop(d);
    int ms = s3_switch(SDR);
    /* the update's restart: the new C5VRX ran (on trial) before ESP-SDR was asked for, or the switch went
     * to the scanner's own start */
    CHECK(ms >= 0, "the switch to ESP-SDR not confirmed: %s", c5b_s3_error());
    s3_loop(1000);
    CHECK(g_run_is == SDR, "runs %s, not ESP-SDR", running());
    CHECK(entry_state(SDR) == ST_PEND, "ESP-SDR's entry %d, not on trial", entry_state(SDR));
    inv("ESP-SDR runs");
    sdr_reboot();
    CHECK(g_run_is == VRX || g_run_is == SCAN, "its REBOOT: runs %s", running());
    int back = g_run_is;
    CHECK(entry_state(back) == ST_VALID, "%s's own entry %d, not VALID", running(), entry_state(back));
    power_cycle();
    CHECK(g_run_is == back, "the power cycled: runs %s, not %s", running(), k_name[back]);
    inv("back");
}

int main(void)
{
    g_verbose = getenv("C5_BOOT_VERBOSE") != NULL;

    g_scn = "the model";
    sel_t e;
    memset(&e, 0xff, sizeof(e));
    e.seq = 44;
    CHECK(sel_crc(&e) == 0x151BEF79u, "otadata CRC %08x, not the shipped otadata.bin's", (unsigned)sel_crc(&e));
    fresh();
    CHECK(g_run_is == SCAN && g_starts == 1, "a fresh Recon starts %s", running());

    const char *only = getenv("C5_BOOT_ONLY");   /* "display": the display's runs alone */
    bool c5_too = !only || strcmp(only, "display") != 0;
    if (c5_too) {
        sdr_and_back(SCAN);
        sdr_and_back(VRX);
        for (int v = 0; v < 4; v++) {
            race(SCAN, v);
            race(VRX, v);
        }
        repeat_before_restart(SCAN);
        repeat_before_restart(VRX);
        take_back(SCAN);
        take_back(VRX);
        replaced();
        confirm_first();
        never_heard();
        nowhere_to_go_back();
        sdr_unloadable();
        updates();
        no_rollback_build();
    }
    int c5_fail = g_fail, c5_checks = g_checks;
    for (int img = VRX; img <= SCAN; img++)
        for (int i = 0; i < S3_DELAYS; i++) s3_run(s3_sdr_after_switch, img * 100 + i);
    for (int i = 0; i < S3_DELAYS; i++) s3_run(s3_sdr_again, i);
    for (int i = 0; i < S3_DELAYS; i++) s3_run(s3_sdr_after_update, i);
    int scenarios_fail = g_fail;
    printf("the display's c5_ota.cpp: %d runs, %d checks, %d failed\n", 4 * S3_DELAYS, g_checks - c5_checks,
           g_fail - c5_fail);

    long starts = 0, sdr = 0, cuts = 0;
    for (unsigned seed = 1; c5_too && seed <= 12; seed++) {
        int c0 = g_cuts;
        walk(seed, 6000, seed % 2 == 0);
        starts += g_starts;
        sdr += g_sdr_starts;
        cuts += g_cuts - c0;
    }
    printf("walks: 12 x 6000 steps, %ld starts, %ld of ESP-SDR, the power lost in %ld otadata writes\n", starts, sdr, cuts);
    printf("c5_boot_test: %d checks, %d failed (%d in the scenarios)%s\n", g_checks, g_fail, scenarios_fail,
           g_fail ? "" : ": ESP-SDR never stays across a restart");
    return g_fail ? 1 : 0;
}
