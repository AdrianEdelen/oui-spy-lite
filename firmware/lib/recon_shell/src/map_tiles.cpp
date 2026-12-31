#if defined(RB_DOOM) && RB_DOOM
#include "app_doom.h"
#endif
/**
 * map_tiles.cpp - the MAP view's tiles: the card, the tile server, the
 * decode and the PSRAM cache. See map_tiles.h. The approach is the Tab5's
 * (tab5-dashboard/src/maptiles.cpp, sdcard.cpp): newest request first, the
 * card before the network, ancestors drawn while a tile loads. The card and
 * the network run a step at a time on the shell loop (map_tiles_service), the
 * JPEG decode on a small task while the MAP is open (decTask).
 */
#include "map_tiles.h"
#include "map_pack_core.h"
#include "map_jpeg.h"
#include "ms_time.h"
#include "ui_bar.h"
#include "rb_ble.h"
#include "apps.h"
#include "launcher.h"

#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "esp_wifi.h"
#include "freertos/semphr.h"
#include "sdmmc_cmd.h"

#include "launcher.h"
#include "rb_mesh.h"
#include "sd_fmt.h"
#include "sd_log.h"
#include "sd_wake_core.h"
#include "sd_zeros_core.h"
#include "shell.h"
#include "app_stick.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "ff.h"
/* Last, so the headers above keep the plain port: Serial here is the console (USB
 * through the room check, the phone's Bluetooth link, MCP's capture), not raw USB,
 * which with a host that stops reading could hold the shell loop up. */
#include "rb_out_redirect.h"

/* ------------------------------------------------------------- layers */
/* The dashboard's layer ids (home-dashboard/tiles.py), also the packs'. */
static const char *const k_lid[MT_LAYERS] = { "esri-sat", "esri-dark", "esri-topo", "esri-street", "usgs-sat", "usgs-topo" };
static const char *const k_lname[MT_LAYERS] = { "SAT", "DARK", "TOPO", "STREET", "USGS SAT", "USGS TOPO" };
static const int8_t k_lmax[MT_LAYERS] = { 19, 16, 19, 19, 16, 16 };
static const bool k_limg[MT_LAYERS] = { true, false, false, false, true, false };   /* imagery: BRIGHT applies */
#define ESRI "https://server.arcgisonline.com/ArcGIS/rest/services/"
#define USGS "https://basemap.nationalmap.gov/arcgis/rest/services/"
static const char *const k_lurl[MT_LAYERS] = {
    ESRI "World_Imagery", ESRI "Canvas/World_Dark_Gray_Base", ESRI "World_Topo_Map", ESRI "World_Street_Map",
    USGS "USGSImageryOnly", USGS "USGSTopo",
};

/* The services' copyright text (their MapServer?f=json, read 2026-11-12; Esri asks for it
 * to be checked now and then, as it changes). "(c)": the screen's font has no sign for it. */
static const char *const k_lsrc[MT_LAYERS] = {
    "Esri, Vantor, Earthstar Geographics, and the GIS User Community",
    "Esri, HERE, Garmin, (c) OpenStreetMap contributors, and the GIS User Community",
    "Esri, HERE, Garmin, Intermap, increment P Corp., GEBCO, USGS, FAO, NPS, NRCAN, GeoBase, IGN, Kadaster NL, "
    "Ordnance Survey, Esri Japan, METI, Esri China (Hong Kong), (c) OpenStreetMap contributors, and the GIS User Community",
    "Esri, HERE, Garmin, USGS, Intermap, INCREMENT P, NRCan, Esri Japan, METI, Esri China (Hong Kong), Esri Korea, "
    "Esri (Thailand), NGCC, (c) OpenStreetMap contributors, and the GIS User Community",
    "USDA, USGS The National Map: Orthoimagery",
    "USGS The National Map: National Boundaries Dataset, 3DEP Elevation Program, Geographic Names Information System, "
    "National Hydrography Dataset, National Land Cover Database, National Structures Dataset, and National "
    "Transportation Dataset; USGS Global Ecosystems; U.S. Census Bureau TIGER/Line data; USFS Road data; Natural Earth "
    "Data; U.S. Department of State HIU; NOAA National Centers for Environmental Information",
};

const char *map_layer_name(int l) { return k_lname[l >= 0 && l < MT_LAYERS ? l : 0]; }
int map_layer_max(int l) { return k_lmax[l >= 0 && l < MT_LAYERS ? l : 0]; }
bool map_layer_esri(int l) { return !strncmp(k_lurl[l >= 0 && l < MT_LAYERS ? l : 0], ESRI, sizeof(ESRI) - 1); }
const char *map_layer_credit(int l) { return map_layer_esri(l) ? "Esri" : "USGS"; }
const char *map_layer_sources(int l) { return k_lsrc[l >= 0 && l < MT_LAYERS ? l : 0]; }

#define NVS_NS "recon-map"
#define DEFAULT_HOST ""                    /* no tile server of one's own until one is set (maphost) */

/* -------------------------------------------------------------- state */
#define CACHE_N   16                     /* decoded tiles, 128 KB each: 2 MB of PSRAM */
#define WANT_N    32
#define MISS_N    256                    /* tiles the card does not have */
#define FAIL_N    64                     /* tiles the server did not give */
#define BUF_N     (96 * 1024)            /* one JPEG */
#define MAX_PACKS 32
#define BURST_MS  12000UL                /* the most the mesh is left alone at once */
#define BURST_GAP 15000UL                /* between bursts */
#define BURST_AHEAD_MAX (2UL * 3600000UL) /* s_nextBurst is never set further ahead (ms_time.h) */
#define FAIL_GAP  60000UL                /* after a failed join */
#define FAIL_RETRY_MS 300000UL           /* a tile the server failed: ask again after */

typedef uint64_t key_t_;
static inline key_t_ tkey(int layer, int z, long x, long y)
{
    return (uint64_t)layer << 56 | (uint64_t)z << 48 | (uint64_t)(x & 0xffffff) << 24 | (uint64_t)(y & 0xffffff);
}

struct Slot { uint16_t *img; key_t_ key; bool valid; uint32_t used; };
static Slot s_cache[CACHE_N];
static uint32_t s_tick;
static key_t_ s_want[WANT_N];
static int s_nwant;
/* Tiles the card lacks: PSRAM, once, at the first one (2 KB that sat in internal RAM,
 * which Bluetooth and Wi-Fi need); only the shell loop touches it. */
static key_t_ *s_miss;                    /* [MISS_N] */
static int s_nmiss, s_missAt;
static struct { key_t_ key; uint32_t ms; } s_fail[FAIL_N];
static int s_failAt;
static volatile uint32_t s_version;
static SemaphoreHandle_t s_mx;
static volatile bool s_active, s_remount = true;
static int s_layer = -1;

/* config (NVS) */
static char s_ssid[33], s_pass[65], s_host[64];
static bool s_wifiOn = true;             /* SETTINGS > WI-FI > CONNECT: off, the Recon never joins (NVS "wifiOn") */
static double s_hlat, s_hlon;
static int s_hz;

/* the network's state for the corner */
enum { NS_OFF, NS_IDLE, NS_JOIN, NS_ONLINE, NS_FAIL, NS_BUSY, NS_SERVER };
/* The Recon never joins Wi-Fi for tiles or drone lookups. A join on the one radio it shares
 * with Bluetooth and the mesh left the Bluetooth controller unable to send to the phone until
 * a reset (rb_ble.h): a phone that showed the Recon connected and heard nothing. Tiles come
 * from the card (packs made on the computer), drone lookups from the phone (faaput). The
 * network code stays for a build that sets this, nothing calls it here. */
static const bool k_join = false;
static volatile uint8_t s_ns = NS_OFF;
static bool s_net;                        /* a burst is on (joining or online) */
static uint32_t s_burstAt, s_nextBurst, s_lastNet;
static uint8_t s_apCh, s_apBssid[6];
static int s_srvFails;
static uint32_t s_netGot, s_netFail, s_cardGot, s_bursts;

/* the card. Every access holds the SPI bus lock (the LCD is on the same bus). */
#define SD_ROOT "/sd"
static sdmmc_card_t *s_card;
static volatile bool s_sdOk;
static uint32_t s_sdGen;                /* mounts so far (the card log's files go with each) */
static char s_sdState[48];              /* "" until the first mount */
static char s_sdSay[320];               /* what the last mount has for the console: the loop says it (sdSay) */
static volatile bool s_sdTask;          /* the start's mount is under way, on a task of its own (map_sd_start) */
static uint32_t s_sdTiles;
static bool s_tilesDir;                 /* the card has /tiles (kept or plain slippy tiles) */

void map_tiles_lock(void) { if (s_mx) xSemaphoreTake(s_mx, portMAX_DELAY); }
void map_tiles_unlock(void) { if (s_mx) xSemaphoreGive(s_mx); }
uint32_t map_tiles_version(void) { return s_version; }

static int slotOf(key_t_ k)
{
    for (int i = 0; i < CACHE_N; ++i)
        if (s_cache[i].valid && s_cache[i].key == k) return i;
    return -1;
}

/* The last view drawn (for DOWNLOAD THIS AREA): its layer, zoom and tile range. */
static struct { int layer, z; long x0, x1, y0, y1; bool ok; } s_view, s_vNow;

void map_tiles_frame(void)
{
    s_nwant = 0;
    s_vNow.ok = false;
}

const uint16_t *map_tile_peek(int layer, int z, long x, long y)
{
    int s = slotOf(tkey(layer, z, x, y));
    if (s < 0) return nullptr;
    s_cache[s].used = ++s_tick;              /* drawn: decodeInsert lets the least recently drawn go */
    return s_cache[s].img;
}

const uint16_t *map_tile(int layer, int z, long x, long y)
{
    if (!s_vNow.ok || s_vNow.z != z || s_vNow.layer != layer) s_vNow = { layer, z, x, x, y, y, true };
    else {
        if (x < s_vNow.x0) s_vNow.x0 = x;
        if (x > s_vNow.x1) s_vNow.x1 = x;
        if (y < s_vNow.y0) s_vNow.y0 = y;
        if (y > s_vNow.y1) s_vNow.y1 = y;
    }
    s_view = s_vNow;
    key_t_ k = tkey(layer, z, x, y);
    int s = slotOf(k);
    if (s >= 0) {
        s_cache[s].used = ++s_tick;
        return s_cache[s].img;
    }
    for (int i = 0; i < s_nwant; ++i)
        if (s_want[i] == k) return nullptr;
    if (s_nwant == WANT_N) {                 /* full: drop the oldest */
        memmove(s_want, s_want + 1, sizeof(s_want[0]) * (WANT_N - 1));
        s_nwant--;
    }
    s_want[s_nwant++] = k;
    return nullptr;
}

static bool missed(key_t_ k)
{
    if (!s_miss) return false;
    for (int i = 0; i < s_nmiss; ++i)
        if (s_miss[i] == k) return true;
    return false;
}
static void addMiss(key_t_ k)
{
    if (!s_miss) {
        s_miss = (key_t_ *)heap_caps_calloc(MISS_N, sizeof(key_t_), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_miss) s_miss = (key_t_ *)heap_caps_calloc(MISS_N, sizeof(key_t_), MALLOC_CAP_8BIT);
        if (!s_miss) return;                  /* no memory: the tile is asked for again */
    }
    s_miss[s_missAt] = k;
    s_missAt = (s_missAt + 1) % MISS_N;
    if (s_nmiss < MISS_N) s_nmiss++;
}
static bool failed(key_t_ k)
{
    uint32_t now = millis();
    for (int i = 0; i < FAIL_N; ++i)
        if (s_fail[i].key == k && s_fail[i].ms && now - s_fail[i].ms < FAIL_RETRY_MS) return true;
    return false;
}
static void addFail(key_t_ k)
{
    s_fail[s_failAt].key = k;
    s_fail[s_failAt].ms = ms_stamp(millis());
    s_failAt = (s_failAt + 1) % FAIL_N;
}

/* --------------------------------------------------------------- config */
static void loadConfig(void)
{
    Preferences p;
    if (!p.begin(NVS_NS, true)) {
        strlcpy(s_host, DEFAULT_HOST, sizeof(s_host));
        if (s_layer < 0) s_layer = MT_SAT;
        return;
    }
    strlcpy(s_ssid, p.getString("ssid", "").c_str(), sizeof(s_ssid));
    strlcpy(s_pass, p.getString("pass", "").c_str(), sizeof(s_pass));
    strlcpy(s_host, p.getString("host", DEFAULT_HOST).c_str(), sizeof(s_host));
    s_wifiOn = p.getBool("wifiOn", true);
    s_hlat = p.getDouble("hlat", 0);
    s_hlon = p.getDouble("hlon", 0);
    s_hz = p.getInt("hz", 0);
    if (s_layer < 0) s_layer = constrain(p.getInt("layer", MT_SAT), 0, MT_SHOWN - 1);
    p.end();
}

int map_layer(void)
{
    if (s_layer < 0) loadConfig();
    return s_layer;
}

void map_set_layer(int layer)
{
    s_layer = constrain(layer, 0, MT_SHOWN - 1);
    Preferences p;
    if (p.begin(NVS_NS, false)) {
        p.putInt("layer", s_layer);
        p.end();
    }
}

/* ------------------------------------------------------------- options */
static const char *const k_oname[MO_N] = { "BRIGHT", "FOLLOW", "TRACKS", "PILOTS", "NODES", "DRONES", "LABELS", "ACC", "SCALE", "WD", "OPEN" };
static const int8_t k_odef[MO_N] = { 2, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0 };
static const int8_t k_omax[MO_N] = { 4, 1, 1, 1, 1, 1, 1, 1, 1, 4, 1 };
static int8_t s_opt[MO_N];
static bool s_optLoaded;

static void optLoad(void)
{
    if (s_optLoaded) return;
    s_optLoaded = true;
    memcpy(s_opt, k_odef, sizeof s_opt);
    Preferences p;
    if (p.begin(NVS_NS, true)) {
        if (p.getBytesLength("opts") == sizeof s_opt) p.getBytes("opts", s_opt, sizeof s_opt);
        p.end();
    }
    for (int i = 0; i < MO_N; ++i) s_opt[i] = constrain(s_opt[i], 0, k_omax[i]);
}

int map_opt(int o) { optLoad(); return o >= 0 && o < MO_N ? s_opt[o] : 0; }
int map_opt_max(int o) { return o >= 0 && o < MO_N ? k_omax[o] : 0; }
const char *map_opt_name(int o) { return o >= 0 && o < MO_N ? k_oname[o] : "?"; }

void map_set_opt(int o, int v)
{
    if (o < 0 || o >= MO_N) return;
    optLoad();
    v = constrain(v, 0, k_omax[o]);
    if (s_opt[o] == v) return;
    s_opt[o] = (int8_t)v;
    Preferences p;
    if (p.begin(NVS_NS, false)) {
        p.putBytes("opts", s_opt, sizeof s_opt);
        p.end();
    }
    if (o == MO_BRIGHT && s_mx) {                 /* the imagery decodes again, lifted */
        map_tiles_lock();
        for (auto &c : s_cache)
            if (c.valid && k_limg[(int)(c.key >> 56)]) c.valid = false;
        s_nmiss = s_missAt = 0;
        s_version++;
        map_tiles_unlock();
    }
    s_version++;
    Serial.printf("MAPOPT {\"%s\":%d}\n", k_oname[o], v);
}

bool map_home(double *lat, double *lon, int *z)
{
    if (!s_hz) return false;
    *lat = s_hlat;
    *lon = s_hlon;
    *z = s_hz;
    return true;
}

/* ------------------------------------------------------------- the card */
static const char k_magic[8] = { 'O', 'S', 'P', 'K', '1', '\n', 0, 0 };
#define PK_HDR   64
#define PK_ENTRY 16
#define PK_BLOCK 256                     /* index entries per sparse step */
#define PK_UNREAD (~0ULL)                /* no tile has this key */

/* Runs of a pack's clusters on the card (rawRead below). */
struct Run { uint32_t fc, cl, n; };      /* the file's clusters fc.. are the card's clusters cl.., n of them */
#define RUN_MAX 64
struct Pack {
    char layer[16];
    uint32_t n;
    uint64_t kmin, kmax;
    uint64_t *sparse;                    /* every PK_BLOCK-th key (PSRAM), PK_UNREAD until a search asks for it */
    FILE *f;
    int8_t raw;                          /* its sectors read straight: 1 yes, 0 not looked at, -1 through FatFs only */
    uint32_t sclust, nclust;             /* its first cluster, the clusters it spans */
    uint32_t walked, cur;                /* runs cover its clusters 0 .. walked-1; cur: the last one's on the card */
    Run *runs;                           /* RUN_MAX (PSRAM), in the file's order */
    int nruns;
};
static Pack s_packs[MAX_PACKS];
static int s_npacks;

static uint64_t rd64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* Packs read straight off the card's sectors. This FatFs has no fast seek: a seek back walks the
 * file's cluster chain from its start, a FAT sector a command, and a read into PSRAM goes a sector
 * a command through a bounce buffer: a tile took 70 to 170 ms, the deeper in its pack the longer.
 * Here each pack's chain is read once into runs of clusters (as far as reads need it, the rest
 * while the map is idle: packsWalk), and a tile comes off its sectors a few at a time through a DMA
 * buffer (RAW_SECS, internal RAM while the MAP is open). A pack whose chain breaks, comes in more
 * than RUN_MAX pieces, or is not on FAT16/32 goes through FatFs as before; so does every pack with
 * `mapraw 0`. Under the SPI bus lock, as everything that uses the card. */
#define RAW_SECS 8
static struct {
    bool ok;
    uint8_t type;                         /* FS_FAT16 or FS_FAT32 */
    uint32_t csize, database, fatbase, fatsecs, nfatent;   /* sectors a cluster; first data, FAT sector; FAT's size; entries */
} s_vol;
static bool s_rawOn = true;               /* `mapraw` */
static uint8_t *s_dma;                    /* RAW_SECS sectors (DMA, internal) */
static uint8_t *s_fat;                    /* a piece of the FAT (PSRAM), RAW_SECS sectors from s_fatLba */
static uint32_t s_fatLba = UINT32_MAX, s_fatN;
static uint32_t s_rawReads, s_rawErrs;    /* sdmmc reads of sectors, those that failed */

static bool dmaBuf(void)
{
    if (s_dma) return true;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 44 * 1024) return false;   /* the radios first */
    s_dma = (uint8_t *)heap_caps_malloc(RAW_SECS * 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    return s_dma != nullptr;
}

static bool sectors(uint32_t lba, uint32_t n)      /* n of them (at most RAW_SECS) into s_dma */
{
    if (!s_dma) return false;
    s_rawReads++;
    if (sdmmc_read_sectors(s_card, s_dma, lba, n) == ESP_OK) return true;
    s_rawErrs++;
    return false;
}

/* The cluster after cl in its chain (or the mark past its end). */
static bool fatNext(uint32_t cl, uint32_t *next)
{
    const uint32_t w = s_vol.type == FS_FAT32 ? 4 : 2, at = cl * w, lba = s_vol.fatbase + at / 512;
    if (lba < s_fatLba || lba >= s_fatLba + s_fatN) {
        uint32_t n = s_vol.fatbase + s_vol.fatsecs - lba;
        if (n > RAW_SECS) n = RAW_SECS;
        s_fatN = 0;
        if (!s_fat && !(s_fat = (uint8_t *)heap_caps_malloc(RAW_SECS * 512, MALLOC_CAP_SPIRAM))) return false;
        if (!n || !sectors(lba, n)) return false;
        memcpy(s_fat, s_dma, n * 512);
        s_fatLba = lba;
        s_fatN = n;
    }
    const uint8_t *p = s_fat + (lba - s_fatLba) * 512 + at % 512;
    *next = w == 4 ? rd32(p) & 0x0FFFFFFF : (uint32_t)(p[0] | p[1] << 8);
    return true;
}

/* p's runs up to its cluster fc; false: not this way (a bad chain: FatFs from now on; a failed read:
 * FatFs this once). */
static bool walkTo(Pack &p, uint32_t fc)
{
    if (p.raw < 0) return false;
    while (p.walked <= fc) {
        if (p.walked >= p.nclust) return false;        /* past its end */
        uint32_t cl = p.sclust;
        if (p.walked && !fatNext(p.cur, &cl)) return false;
        if (cl < 2 || cl >= s_vol.nfatent) { p.raw = -1; return false; }   /* the chain ends early, or is broken */
        if (p.nruns && p.runs[p.nruns - 1].cl + p.runs[p.nruns - 1].n == cl) p.runs[p.nruns - 1].n++;
        else if (p.nruns == RUN_MAX) { p.raw = -1; return false; }          /* in too many pieces */
        else p.runs[p.nruns++] = { p.walked, cl, 1 };
        p.cur = cl;
        p.walked++;
    }
    return true;
}

static bool rawOk(const Pack &p) { return s_rawOn && s_vol.ok && p.raw == 1 && dmaBuf(); }

/* p's runs as far as its byte upto? If not, a piece more of its chain read (a FAT piece: 32 MB of
 * the pack at 32 KB a cluster on FAT32), for the next step. */
static bool walkAhead(Pack &p, uint32_t upto)
{
    const uint32_t fc = upto / (s_vol.csize * 512);
    if (p.walked <= fc) walkTo(p, min(p.walked + RAW_SECS * 512 / (s_vol.type == FS_FAT32 ? 4 : 2), fc + 1) - 1);
    return p.walked > fc && p.raw == 1;
}

/* len bytes at off of p into dst off its sectors; false: not this way. */
static bool rawRead(Pack &p, uint32_t off, uint32_t len, uint8_t *dst)
{
    const uint32_t cb = s_vol.csize * 512;
    while (len) {
        const uint32_t fc = off / cb, in = off % cb;
        if (!walkTo(p, fc)) return false;
        int lo = 0, hi = p.nruns - 1;         /* the run fc is in */
        while (lo < hi) {
            const int mid = (lo + hi + 1) / 2;
            if (p.runs[mid].fc <= fc) lo = mid;
            else hi = mid - 1;
        }
        const Run &u = p.runs[lo];
        const uint64_t left = (uint64_t)(u.fc + u.n - fc) * cb - in;      /* of the run from here (as far as walked) */
        const uint32_t lba = s_vol.database + (u.cl + (fc - u.fc) - 2) * s_vol.csize + in / 512, so = in % 512;
        const uint32_t want = len < left ? len : (uint32_t)left;
        uint32_t ns = (so + want + 511) / 512;
        if (ns > RAW_SECS) ns = RAW_SECS;
        if (!sectors(lba, ns)) return false;
        uint32_t got = ns * 512 - so;
        if (got > want) got = want;
        memcpy(dst, s_dma + so, got);
        dst += got;
        off += got;
        len -= got;
    }
    return true;
}

/* A pack just opened: where it starts on the card, how many clusters it spans. */
static void rawOpen(Pack &p, const char *path)
{
    p.raw = -1;
    const char *rel = strncmp(path, SD_ROOT, sizeof(SD_ROOT) - 1) ? nullptr : path + sizeof(SD_ROOT) - 1;
    const BYTE pd = ff_diskio_get_pdrv_card(s_card);
    const size_t pl = rel ? strlen(rel) + 8 : 0;      /* FatFs's path after the object: not on the loop's stack */
    FIL *f = rel && pd != 0xFF ? (FIL *)heap_caps_malloc(sizeof(FIL) + pl, MALLOC_CAP_SPIRAM) : nullptr;
    if (!f) return;
    char *ff = (char *)(f + 1);
    snprintf(ff, pl, "%u:%s", (unsigned)pd, rel);
    if (f_open(f, ff, FA_READ) == FR_OK) {
        const FATFS *v = f->obj.fs;
        if (!s_vol.ok && (v->fs_type == FS_FAT16 || v->fs_type == FS_FAT32) && v->ssize == 512 &&
            s_card->csd.sector_size == 512) {
            s_vol = { true, v->fs_type, v->csize, v->database, v->fatbase, v->fsize, v->n_fatent };
            s_fatN = 0;
        }
        const uint32_t size = (uint32_t)f->obj.objsize, cb = s_vol.csize * 512;
        if (s_vol.ok && f->obj.sclust >= 2 && size &&
            (p.runs = (Run *)heap_caps_malloc(RUN_MAX * sizeof(Run), MALLOC_CAP_SPIRAM))) {
            p.sclust = f->obj.sclust;
            p.nclust = (size + cb - 1) / cb;
            p.walked = p.cur = 0;
            p.nruns = 0;
            p.raw = 1;
        }
        f_close(f);
    }
    free(f);
}

/* The packs' index blocks read last: the tiles about a view come from a few of them. */
#define IDX_N 8
static struct { int pack; uint32_t blk, used; uint8_t *d; } s_idx[IDX_N];
static uint32_t s_idxTick, s_idxReads, s_idxUs;    /* blocks read off the card, and the time */
static void idxForget(void) { for (auto &c : s_idx) c.pack = -1; }

/* Block b of pack i's index (cnt entries); null: not readable. */
static const uint8_t *idxBlock(int i, uint32_t b, uint32_t cnt)
{
    int at = 0;
    for (int j = 0; j < IDX_N; ++j) {
        if (s_idx[j].pack == i && s_idx[j].blk == b && s_idx[j].d) {
            s_idx[j].used = ++s_idxTick;
            return s_idx[j].d;
        }
        if (s_idx[at].pack >= 0 && (s_idx[j].pack < 0 || s_idx[j].used < s_idx[at].used)) at = j;
    }
    auto &c = s_idx[at];
    c.pack = -1;
    if (!c.d && !(c.d = (uint8_t *)heap_caps_malloc(PK_BLOCK * PK_ENTRY, MALLOC_CAP_SPIRAM))) return nullptr;
    Pack &p = s_packs[i];
    const uint32_t t0 = micros(), off = PK_HDR + b * PK_BLOCK * PK_ENTRY, len = cnt * PK_ENTRY;
    bool ok = rawOk(p) && rawRead(p, off, len, c.d);
    if (!ok) ok = !fseek(p.f, (long)off, SEEK_SET) && fread(c.d, 1, len, p.f) == len;
    s_idxReads++;
    s_idxUs += micros() - t0;
    if (!ok) return nullptr;
    c.pack = i;
    c.blk = b;
    c.used = ++s_idxTick;
    return c.d;
}

/* len bytes of p at off into buf. */
static bool packData(Pack &p, uint32_t off, uint32_t len, uint8_t *buf)
{
    return (rawOk(p) && rawRead(p, off, len, buf)) || (!fseek(p.f, (long)off, SEEK_SET) && fread(buf, 1, len, p.f) == len);
}

/* The first key of p's index block b: off the card the first time, kept from then on. */
static bool sparseAt(Pack &p, uint32_t b, uint64_t *key)
{
    if (p.sparse[b] == PK_UNREAD) {
        uint8_t e[8];
        if (!packData(p, PK_HDR + b * PK_BLOCK * PK_ENTRY, sizeof e, e)) return false;
        p.sparse[b] = rd64(e);
    }
    *key = p.sparse[b];
    return true;
}

static void openPack(const char *path)
{
    if (s_npacks == MAX_PACKS) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    uint8_t h[PK_HDR];
    if (fread(h, 1, PK_HDR, f) != PK_HDR || memcmp(h, k_magic, 8)) { fclose(f); return; }
    Pack &p = s_packs[s_npacks];
    memcpy(p.layer, h + 8, 15);
    p.layer[15] = 0;
    p.n = rd32(h + 24);
    p.kmin = rd64(h + 28);
    p.kmax = rd64(h + 36);
    uint32_t ns = (p.n + PK_BLOCK - 1) / PK_BLOCK;
    struct stat st;                       /* cut short: its index is not all there (off_t is 32 bits here, a file up to 4 GB) */
    if (!p.n || fstat(fileno(f), &st) || (uint32_t)st.st_size < PK_HDR + (uint64_t)p.n * PK_ENTRY) { fclose(f); return; }
    p.sparse = (uint64_t *)heap_caps_malloc(ns * 8, MALLOC_CAP_SPIRAM);
    if (!p.sparse) { fclose(f); return; }
    memset(p.sparse, 0xff, ns * 8);       /* PK_UNREAD: each read as a search first asks for it (map_pack_core.h) */
    p.f = f;
    rawOpen(p, path);
    s_sdTiles += p.n;
    s_npacks++;
}

static void rdForget(void);               /* the tile coming off this card */
static void sdUnmount(void)
{
    rdForget();
    sdlog_card_closing();                 /* the log's files closed while the card is still there */
    for (int i = 0; i < s_npacks; ++i) {
        if (s_packs[i].f) fclose(s_packs[i].f);
        free(s_packs[i].sparse);
        free(s_packs[i].runs);
    }
    s_vol.ok = false;                     /* the next card's FAT is its own */
    s_fatN = 0;
    idxForget();
    memset(s_packs, 0, sizeof(s_packs));
    s_npacks = 0;
    s_sdTiles = 0;
    s_tilesDir = false;
    s_sdOk = false;
    if (s_card) esp_vfs_fat_sdcard_unmount(SD_ROOT, s_card);
    s_card = nullptr;
}

/* The card told to start over, over the bare bus, before its driver speaks to it (sd_wake_core.h). The bus is this
 * one's from the first byte to the last, its CS by hand. */
static void sdWake(SdWake *w)
{
    struct Io {
        spi_device_handle_t dev = nullptr;
        void cs(bool low) { gpio_set_level((gpio_num_t)PIN_SD_CS, !low); }
        void bytes(uint8_t *b)
        {
            spi_transaction_t t = {};
            t.length = SD_WAKE_N * 8;
            t.tx_buffer = t.rx_buffer = b;
            if (spi_device_polling_transmit(dev, &t) != ESP_OK) memset(b, 0xff, SD_WAKE_N);
        }
    } io;
    *w = { 0, 0xff, false };
    spi_device_interface_config_t c = {};
    c.clock_speed_hz = 400 * 1000;
    c.spics_io_num = -1;
    c.queue_size = 1;
    if (spi_bus_add_device(SPI2_HOST, &c, &io.dev) != ESP_OK) return;
    gpio_set_level((gpio_num_t)PIN_SD_CS, 1);               /* (its driver leaves the pin an input, pulled up, when it goes) */
    gpio_set_direction((gpio_num_t)PIN_SD_CS, GPIO_MODE_OUTPUT);
    spi_device_acquire_bus(io.dev, portMAX_DELAY);
    sd_wake(io, w);
    spi_device_release_bus(io.dev);
    spi_bus_remove_device(io.dev);
}

/* The driver's way to the card: what it asks with put right (sd_spi_arg). */
static esp_err_t sdTx(int slot, sdmmc_command_t *c)
{
    c->arg = sd_spi_arg(c->opcode, c->arg);
    return sdspi_host_do_transaction(slot, c);
}

/* FatFs's way to the card once it is mounted: IDF's own (diskio_sdmmc.c), runs of zeros but for (sd_zeros_core.h). */
extern "C" {
DSTATUS ff_sdmmc_initialize(BYTE pdrv);
DSTATUS ff_sdmmc_status(BYTE pdrv);
DRESULT ff_sdmmc_read(BYTE pdrv, BYTE *buf, DWORD sector, UINT count);
DRESULT ff_sdmmc_write(BYTE pdrv, const BYTE *buf, DWORD sector, UINT count);
DRESULT ff_sdmmc_ioctl(BYTE pdrv, BYTE cmd, void *buf);
}
static SdZeros s_zeros;
struct ZeroDisk {
    BYTE pdrv;
    bool zeros(uint32_t at, uint32_t n)
    {
        static const uint8_t k_none[512] = { 0 };
        /* 8 KB a write; the radios first, as in dmaBuf */
        const uint32_t secs = n < 2 ? 0 : heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 44 * 1024 ? 4 : 16;
        uint8_t *b = secs ? (uint8_t *)heap_caps_calloc(secs, 512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) : nullptr;
        bool ok = true;
        while (n && ok) {
            const uint32_t k = !b ? 1 : n < secs ? n : secs;
            ok = ff_sdmmc_write(pdrv, b ? b : k_none, at, k) == RES_OK;
            at += k;
            n -= k;
        }
        heap_caps_free(b);
        return ok;
    }
};
static DRESULT zRead(BYTE pdrv, BYTE *buf, DWORD sector, UINT count)
{
    ZeroDisk d = { pdrv };
    return s_zeros.settle(d) ? ff_sdmmc_read(pdrv, buf, sector, count) : RES_ERROR;
}
static DRESULT zWrite(BYTE pdrv, const BYTE *buf, DWORD sector, UINT count)
{
    ZeroDisk d = { pdrv };
    bool waits;
    if (!s_zeros.write(d, buf, sector, count, &waits)) return RES_ERROR;
    return waits ? RES_OK : ff_sdmmc_write(pdrv, buf, sector, count);
}
static DRESULT zIoctl(BYTE pdrv, BYTE cmd, void *buf)
{
    ZeroDisk d = { pdrv };
    return s_zeros.settle(d) ? ff_sdmmc_ioctl(pdrv, cmd, buf) : RES_ERROR;
}

/* What a mount has for the console. The start's own runs on a task of its own, and the console's way out (the phone,
 * MCP: rb_out_redirect.h) is the loop's. */
static void sdSay(void)
{
    if (!s_sdSay[0]) return;
    Serial.println(s_sdSay);
    s_sdSay[0] = 0;
}

#if RB_APP_STICK
static bool s_alone;                      /* the app stick's start: the card, none of the packs, no log */
void map_sd_alone(void) { s_alone = true; }
#else
static const bool s_alone = false;
#endif

/* The card and its packs, from the start. The bus lock is let go of between the pieces: the first screen does not wait
 * for all of it. s_sdOk last: until then the loop sees no card. */
static void sdMount(void)
{
    shell_spi_lock();
    sdUnmount();
    s_sdGen++;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    host.max_freq_khz = 20000;
    host.do_transaction = sdTx;
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.host_id = SPI2_HOST;
    dev.gpio_cs = (gpio_num_t)PIN_SD_CS;
    esp_vfs_fat_mount_config_t mc = {};
    mc.format_if_mount_failed = false;
    mc.max_files = MAX_PACKS + 4;
    mc.allocation_unit_size = 16 * 1024;
    const uint32_t t0 = millis();
    /* One that answers is tried three times: each failure so far was over at the next try. */
    SdWake w;
    esp_err_t e;
    int tries = 0;
    do {
        sdWake(&w);
        e = esp_vfs_fat_sdspi_mount(SD_ROOT, &host, &dev, &mc, &s_card);
    } while (e != ESP_OK && e != ESP_FAIL && w.heard && ++tries < 3);
    char how[64] = "";
    if (tries || w.tries != 1 || w.first != 0x01)
        snprintf(how, sizeof how, ", %d tries, told to start over %d times, first answer %02X", tries + (e == ESP_OK || !w.heard), w.tries, w.first);
    if (e != ESP_OK) {
        s_card = nullptr;
        shell_spi_unlock();
        /* (one that answers and does not start is not NO CARD: it is in, and the slot is fine) */
        snprintf(s_sdState, sizeof(s_sdState), e == ESP_FAIL ? "CARD NOT FAT32" : w.heard ? "CARD NOT READY" : "NO CARD");
        snprintf(s_sdSay, sizeof s_sdSay, "[MAP] no card (%s, %lu ms%s)", esp_err_to_name(e), (unsigned long)(millis() - t0), how);
        gpio_set_level((gpio_num_t)PIN_SD_CS, 1);           /* (held high: its driver has let go of the pin) */
        gpio_set_direction((gpio_num_t)PIN_SD_CS, GPIO_MODE_OUTPUT);
        return;
    }
    static const ff_diskio_impl_t k_disk = { ff_sdmmc_initialize, ff_sdmmc_status, zRead, zWrite, zIoctl };
    s_zeros = SdZeros();
    ff_diskio_register(ff_diskio_get_pdrv_card(s_card), &k_disk);
    const uint32_t t1 = millis();
    if (DIR *t = opendir(SD_ROOT "/tiles")) {
        s_tilesDir = true;
        closedir(t);
    }
    DIR *d = s_alone ? nullptr : opendir(SD_ROOT "/maps");
    while (dirent *de = d ? readdir(d) : nullptr) {
        size_t l = strlen(de->d_name);
        if (l > 4 && !strcasecmp(de->d_name + l - 4, ".pak") && strncmp(de->d_name, "._", 2)) {       /* not macOS's ._ files */
            char p[300];
            snprintf(p, sizeof(p), SD_ROOT "/maps/%s", de->d_name);
            openPack(p);
            shell_spi_unlock();
            shell_spi_lock();
        }
    }
    if (d) closedir(d);
    shell_spi_unlock();
    const uint64_t mb = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size / (1024 * 1024);
    snprintf(s_sdState, sizeof(s_sdState), "CARD %d PACK%s", s_npacks, s_npacks == 1 ? "" : "S");
    snprintf(s_sdSay, sizeof s_sdSay, "[MAP] card %s, %llu MB, %d map pack(s), %lu tiles in packs (%lu ms: the card %lu, the packs %lu%s)",
             s_card->cid.name, (unsigned long long)mb, s_npacks, (unsigned long)s_sdTiles,
             (unsigned long)(millis() - t0), (unsigned long)(t1 - t0), (unsigned long)(millis() - t1), how);
    __sync_synchronize();
    s_sdOk = true;
}

/* The start's mount (shell.cpp, lcd_init): on a task of its own while the panel is in its reset, half a second in which
 * nobody else wants the bus, so that the card hears the first words there are on it. With it what else would hold the
 * loop: the count of what is free, the card log's folder for this session. */
static void sdTask(void *)
{
    const uint32_t t0 = millis();
    sdMount();
    const uint32_t t1 = millis();
    uint64_t total, freeb;
    if (!s_alone && map_sd_space(&total, &freeb)) {
        const uint32_t t2 = millis();
        sdlog_card_ahead(freeb);
        const size_t n = strlen(s_sdSay);
        snprintf(s_sdSay + n, sizeof s_sdSay - n, "; from %lu ms, its room %lu ms, the log's folder %lu ms, %u B of stack left",
                 (unsigned long)t0, (unsigned long)(t2 - t1), (unsigned long)(millis() - t2), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    }
    s_version++;
    __sync_synchronize();
    s_sdTask = false;
    vTaskDelete(nullptr);
}

void map_sd_start(void)
{
    s_remount = false;
    s_sdTask = true;
    /* On the loop's core, as the clip's tasks that draw and the bus's interrupt: IDF's lock on the bus (spi_bus_lock.c,
     * 4.4) can lose a hand-over when the interrupt is on the other core than who wants the bus, and then nobody has it
     * and everybody waits for it, for good. */
    if (xTaskCreatePinnedToCore(sdTask, "card", 6144, nullptr, 2, nullptr, 1) == pdPASS) return;
    s_sdTask = false;                     /* no room: the loop's first look mounts it */
    s_remount = true;
}

bool map_sd_busy(void) { return s_sdTask; }

static size_t readFile(const char *path, uint8_t *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap, f);
    bool whole = n < cap || fgetc(f) == EOF;
    fclose(f);
    return whole ? n : 0;
}

/* The first pack from i on that has a tile: which, where its JPEG is in it; -1: none. */
static int packFind(int i, int layer, int z, long x, long y, uint32_t *off, uint32_t *len)
{
    const char *lid = k_lid[layer];
    const uint64_t key = (uint64_t)z << 48 | (uint64_t)x << 24 | (uint64_t)y;
    for (; i < s_npacks; i++) {
        Pack &p = s_packs[i];
        if (key < p.kmin || key > p.kmax || strcmp(p.layer, lid)) continue;
        const uint32_t ns = (p.n + PK_BLOCK - 1) / PK_BLOCK;
        uint32_t lo;
        if (!pack_block_of(ns, key, [&p](uint32_t b, uint64_t *k) { return sparseAt(p, b, k); }, &lo)) continue;
        const uint32_t cnt = min((uint32_t)PK_BLOCK, p.n - lo * PK_BLOCK);
        const uint8_t *blk = idxBlock(i, lo, cnt);
        if (!blk) continue;
        int a = 0, b = (int)cnt - 1;
        while (a <= b) {
            int m = (a + b) / 2;
            uint64_t k = rd64(blk + m * PK_ENTRY);
            if (k == key) {
                *off = rd32(blk + m * PK_ENTRY + 8), *len = rd32(blk + m * PK_ENTRY + 12);
                return i;
            }
            if (k < key) a = m + 1;
            else b = m - 1;
        }
    }
    return -1;
}

/* A tile's JPEG from the card into buf: its length, 0 = not there. */
static size_t sdTile(int layer, int z, long x, long y, uint8_t *buf, size_t cap)
{
    if (!s_sdOk) return 0;
    const char *lid = k_lid[layer];
    size_t got = 0;
    shell_spi_lock();
    uint32_t off, len;
    for (int i = packFind(0, layer, z, x, y, &off, &len); i >= 0 && !got; i = packFind(i + 1, layer, z, x, y, &off, &len))
        if (len <= cap && packData(s_packs[i], off, len, buf)) got = len;
    char path[96];
    static const char *const ext[] = { "", ".jpg", ".jpeg" };
    const int nf = s_tilesDir ? 3 : 0;            /* no /tiles on the card: no five looks for it a tile */
    for (int i = 0; i < nf && !got; ++i) {
        snprintf(path, sizeof(path), SD_ROOT "/tiles/%s/%d/%ld/%ld%s", lid, z, x, y, ext[i]);
        got = readFile(path, buf, cap);
    }
    for (int i = 1; i < nf && !got; ++i) {
        snprintf(path, sizeof(path), SD_ROOT "/tiles/%d/%ld/%ld%s", z, x, y, ext[i]);
        got = readFile(path, buf, cap);
    }
    shell_spi_unlock();
    return got;
}

/* A downloaded tile, kept: the Tab5's layout (no extension). */
static void sdKeep(int layer, int z, long x, long y, const uint8_t *buf, size_t n)
{
    if (!s_sdOk) return;
    char p[96];
    shell_spi_lock();
    int l = snprintf(p, sizeof(p), SD_ROOT "/tiles");
    mkdir(p, 0775);
    s_tilesDir = true;
    l += snprintf(p + l, sizeof(p) - l, "/%s", k_lid[layer]);
    mkdir(p, 0775);
    l += snprintf(p + l, sizeof(p) - l, "/%d", z);
    mkdir(p, 0775);
    l += snprintf(p + l, sizeof(p) - l, "/%ld", x);
    mkdir(p, 0775);
    snprintf(p + l, sizeof(p) - l, "/%ld", y);
    if (FILE *f = fopen(p, "wb")) {
        bool ok = fwrite(buf, 1, n, f) == n;
        fclose(f);
        if (!ok) remove(p);
    }
    shell_spi_unlock();
}

/* --------------------------------------------------------------- decode */
/* BRIGHT: a gamma lift with a little gain for imagery (shadows opened up,
 * highlights kept), built when the option changes. */
static uint8_t s_lut[256];
static int s_lutFor = -1;
static const uint8_t *brightLut(int layer)
{
    int b = map_opt(MO_BRIGHT);
    if (!k_limg[layer] || b <= 0) return nullptr;
    if (s_lutFor != b) {
        static const float gam[5] = { 1.0f, 0.75f, 0.60f, 0.50f, 0.42f }, gain[5] = { 1.0f, 1.08f, 1.14f, 1.20f, 1.26f };
        for (int i = 0; i < 256; ++i) {
            float v = powf(i / 255.0f, gam[b]) * gain[b] * 255.0f;
            s_lut[i] = v > 255 ? 255 : (uint8_t)v;
        }
        s_lutFor = b;
    }
    return s_lut;
}

/* Decode into a cache slot (the least recently drawn), then show it. work: the decoder's pool
 * (map_jpeg.h). One at a time (the decode task, or the loop when there is none). */
static bool decodeInsert(key_t_ k, const uint8_t *buf, size_t n, void *work)
{
    map_tiles_lock();
    if (slotOf(k) >= 0) { map_tiles_unlock(); return true; }
    int s = 0;
    for (int i = 0; i < CACHE_N; ++i) {
        if (!s_cache[i].valid) { s = i; break; }
        if (s_cache[i].used < s_cache[s].used) s = i;
    }
    s_cache[s].valid = false;                     /* the map no longer draws it */
    uint16_t *img = s_cache[s].img;
    map_tiles_unlock();
    if (!img) {
        img = (uint16_t *)heap_caps_malloc(MT_TILE * MT_TILE * 2, MALLOC_CAP_SPIRAM);
        if (!img) return false;
        s_cache[s].img = img;
    }
    memset(img, 0, MT_TILE * MT_TILE * 2);
    if (!map_jpeg_decode(buf, n, img, MT_TILE, MT_TILE, brightLut((int)(k >> 56)), work)) return false;
    map_tiles_lock();
    s_cache[s].key = k;
    s_cache[s].valid = true;
    s_cache[s].used = ++s_tick;
    __atomic_fetch_add(&s_version, 1, __ATOMIC_RELAXED);
    map_tiles_unlock();
    return true;
}

/* ----------------------------------------------------------- the decode task */
/* A tile's JPEG takes the ROM's decoder 80-110 ms. On the shell loop that held the map still each
 * time a tile came in, so a pan stopped wherever the map filled. It runs on a task of its own on
 * core 0, at the loop's priority (the radios' tasks go before it), while the MAP is open: its stack
 * (DEC_STACK, the decoder's pool in it) is internal RAM, given back when the MAP closes, and none is
 * started when that would leave the radios less than DEC_KEEP (then the loop decodes, as before).
 * The loop reads the card and hands it one tile at a time; the tile shows when it is done (the
 * version moves, the map draws). */
#define DEC_STACK 6144
#define DEC_KEEP  (40 * 1024)
enum { DEC_IDLE, DEC_BUSY, DEC_DONE };
static struct {
    TaskHandle_t task;
    SemaphoreHandle_t go;                 /* a tile to do, or time to go */
    uint8_t *buf;                         /* the JPEG (PSRAM, BUF_N) */
    key_t_ k;
    size_t n;
    bool net, ok, quit;
    int bright;                           /* MO_BRIGHT as it started */
    uint32_t us, stackFree;               /* its decode; the least stack it has left (bytes) */
    uint32_t noRoom;                      /* tiles the loop decoded: no room for the task */
    uint8_t state;
} s_dec;
static uint8_t decState(void) { return __atomic_load_n(&s_dec.state, __ATOMIC_ACQUIRE); }
static void decSet(uint8_t v) { __atomic_store_n(&s_dec.state, v, __ATOMIC_RELEASE); }

static void decTask(void *)
{
    alignas(4) uint8_t work[MAP_JPEG_WORK];
    for (;;) {
        xSemaphoreTake(s_dec.go, portMAX_DELAY);
        if (decState() == DEC_BUSY) {
            const uint32_t t0 = micros();
            s_dec.ok = decodeInsert(s_dec.k, s_dec.buf, s_dec.n, work);
            s_dec.us = micros() - t0;
            const uint32_t left = uxTaskGetStackHighWaterMark(nullptr);
            if (!s_dec.stackFree || left < s_dec.stackFree) s_dec.stackFree = left;
            decSet(DEC_DONE);
            vTaskDelay(1);                    /* core 0's idle task gets a turn between two tiles */
        }
        if (__atomic_load_n(&s_dec.quit, __ATOMIC_ACQUIRE) && decState() != DEC_BUSY) break;
    }
    __atomic_store_n(&s_dec.task, (TaskHandle_t) nullptr, __ATOMIC_RELEASE);
    vTaskDelete(nullptr);
}

static bool decHasTask(void) { return __atomic_load_n(&s_dec.task, __ATOMIC_ACQUIRE) != nullptr; }

static void decStart(void)
{
    if (!s_active || decHasTask()) return;
    if (!s_dec.go && !(s_dec.go = xSemaphoreCreateBinary())) return;
    const size_t in = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (in < DEC_KEEP + DEC_STACK || heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < DEC_STACK + 2048) return;
    __atomic_store_n(&s_dec.quit, false, __ATOMIC_RELEASE);
    if (xTaskCreatePinnedToCore(decTask, "mapjpg", DEC_STACK, nullptr, 1, &s_dec.task, 0) != pdPASS)
        __atomic_store_n(&s_dec.task, (TaskHandle_t) nullptr, __ATOMIC_RELEASE);
}

/* MAP closed: the task goes once its tile is done, and its stack with it. */
static void decStop(void)
{
    __atomic_store_n(&s_dec.quit, true, __ATOMIC_RELEASE);
    if (decHasTask() && s_dec.go) xSemaphoreGive(s_dec.go);
}

/* Free for a tile? (decHarvest first: a finished one is counted.) */
static bool decReady(void)
{
    const uint8_t st = decState();
    if (st == DEC_BUSY) {
        if (!decHasTask()) decStart();        /* it went as the MAP closed, its tile with it: one takes it up */
        return false;
    }
    if (st != DEC_IDLE) return false;
    if (!s_dec.buf && !(s_dec.buf = (uint8_t *)heap_caps_malloc(BUF_N, MALLOC_CAP_SPIRAM))) return false;
    decStart();
    return true;
}

/* k's JPEG is in s_dec.buf, n bytes of it. */
static void decHand(key_t_ k, size_t n, bool net)
{
    s_dec.k = k;
    s_dec.n = n;
    s_dec.net = net;
    s_dec.bright = map_opt(MO_BRIGHT);
    if (!decHasTask()) {                      /* no room for the task: the loop does it, as it always did */
        static uint8_t *work = (uint8_t *)heap_caps_malloc(MAP_JPEG_WORK, MALLOC_CAP_SPIRAM);
        const uint32_t t0 = micros();
        s_dec.ok = work && decodeInsert(k, s_dec.buf, n, work);
        s_dec.us = micros() - t0;
        s_dec.noRoom++;
        decSet(DEC_DONE);
        return;
    }
    decSet(DEC_BUSY);
    xSemaphoreGive(s_dec.go);
}

#if defined(RB_DOOM) && RB_DOOM
bool map_tiles_let_go(void)
{
    if (!s_mx) return true;                   /* no map yet */
    if (decState() == DEC_BUSY && decHasTask()) return false;   /* it writes into one of them */
    map_tiles_lock();
    for (auto &c : s_cache) {
        c.valid = false;
        free(c.img);
        c.img = nullptr;
    }
    map_tiles_unlock();
    return true;
}
#endif

/* -------------------------------------------------------------- network */
static size_t readBody(HTTPClient &h, uint8_t *buf, size_t cap)
{
    size_t n = 0;
    int len = h.getSize();
    WiFiClient *s = h.getStreamPtr();
    uint32_t t0 = millis();
    while (n < cap && millis() - t0 < 6000) {
        int a = s->available();
        if (a > 0) {
            n += s->readBytes(buf + n, min((size_t)a, cap - n));
            if (len > 0 && (int)n >= len) break;
        } else if (!h.connected()) {
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    return len > 0 && (int)n != len ? 0 : n;
}

static void netEnd(uint32_t gap)
{
    WiFi.disconnect(false);
    rbmesh_radio_return();
    rb_ble_radio_used();                         /* a join can wedge the Bluetooth controller: rb_ble.h */
    s_net = false;
    s_nextBurst = millis() + gap;
    if (s_ns == NS_ONLINE || s_ns == NS_JOIN) s_ns = NS_IDLE;
    s_version++;
    Serial.printf("[MAP] wifi off, mesh back (%lu ms; %lu tiles from the server so far)\n",
                  (unsigned long)(millis() - s_burstAt), (unsigned long)s_netGot);
}

/* Start a burst: borrow the radio, start joining (map_tiles_service sees it
 * through). */
static bool netBegin(void)
{
    if (!k_join || !s_wifiOn) {                   /* never joins (k_join), or switched off */
        s_nextBurst = millis() + (k_join ? FAIL_GAP : 3600000UL);
        return false;
    }
    if (!rbmesh_radio_borrow()) {
        s_ns = NS_BUSY;
        s_nextBurst = millis() + FAIL_GAP;
        s_version++;
        return false;
    }
    s_burstAt = millis();
    s_bursts++;
    wifi_mode_t m = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&m) != ESP_OK || m == WIFI_MODE_NULL) {
        WiFi.persistent(false);
        WiFi.mode(WIFI_STA);
    }
    WiFi.setAutoReconnect(false);
    if (s_apCh) WiFi.begin(s_ssid, s_pass[0] ? s_pass : nullptr, s_apCh, s_apBssid);
    else WiFi.begin(s_ssid, s_pass[0] ? s_pass : nullptr);
    s_net = true;
    s_ns = NS_JOIN;
    s_version++;
    return true;
}

/* A burst that is joining: on, still waiting, or given up. True = online. */
static bool netJoined(void)
{
    if (s_ns != NS_JOIN) return true;
    if (WiFi.status() == WL_CONNECTED) {
        s_apCh = WiFi.channel();
        memcpy(s_apBssid, WiFi.BSSID(), 6);
        Serial.printf("[MAP] joined \"%s\" ch%u in %lu ms, %s\n", s_ssid, s_apCh, (unsigned long)(millis() - s_burstAt),
                      WiFi.localIP().toString().c_str());
        s_srvFails = 0;
        s_ns = NS_ONLINE;
        s_lastNet = millis();
        s_version++;
        return true;
    }
    if (millis() - s_burstAt > 10000) {
        Serial.printf("[MAP] could not join \"%s\" (status %d)\n", s_ssid, (int)WiFi.status());
        s_apCh = 0;                               /* scan for it next time */
        netEnd(FAIL_GAP);
        s_ns = NS_FAIL;
    }
    return false;
}

/* The internet straight from the Recon's Wi-Fi: the phone app's layers
 * (tiles.dart), Esri and USGS The National Map. One TLS client, kept open
 * between tiles. */
#define INET_UA "OUI-SPY-Recon/1.0 (map tiles for a handheld)"
static size_t inetFetch(int layer, int z, long x, long y, uint8_t *buf, size_t cap)
{
    char url[160];
    if (layer < 0 || layer >= MT_LAYERS || z > k_lmax[layer]) return 0;
    snprintf(url, sizeof url, "%s/MapServer/tile/%d/%ld/%ld", k_lurl[layer], z, y, x);
    static WiFiClientSecure *tls;
    if (!tls) {
        tls = new WiFiClientSecure();
        tls->setInsecure();                       /* no CA bundle on the Recon; public imagery only */
    }
    HTTPClient h;
    h.setReuse(true);
    h.setConnectTimeout(4000);
    h.setTimeout(8000);
    if (!h.begin(*tls, url)) return 0;
    h.addHeader("User-Agent", INET_UA);
    int code = h.GET();
    size_t n = code == 200 ? readBody(h, buf, cap) : 0;
    h.end();
    /* Esri answers gaps and over-zoom with a small "not yet available" tile: not a tile */
    if (layer == MT_SAT && z > 16 && n < 6000) n = 0;
    return n;
}

/* The home dashboard's tile server (it caches what it fetched). */
static size_t dashFetch(int layer, int z, long x, long y, uint8_t *buf, size_t cap)
{
    char url[128];
    map_tiles_lock();
    bool none = !s_host[0];
    snprintf(url, sizeof(url), "http://%s/tiles/%s/%d/%ld/%ld", s_host, k_lid[layer], z, x, y);
    map_tiles_unlock();
    if (none) return 0;                           /* no tile server set: the internet's tiles alone */
    WiFiClient c;
    HTTPClient h;
    h.setConnectTimeout(2500);
    h.setTimeout(5000);
    if (!h.begin(c, url)) return 0;
    int code = h.GET();
    size_t n = code == 200 ? readBody(h, buf, cap) : 0;
    h.end();
    return code < 0 ? (size_t)-1 : n;             /* -1: nothing answered */
}

/* Order: the card (pick() already asked it), the internet, the dashboard. */
static size_t netFetch(int layer, int z, long x, long y, uint8_t *buf, size_t cap)
{
    size_t n = inetFetch(layer, z, x, y, buf, cap);
    if (n) { s_srvFails = 0; return n; }
    n = dashFetch(layer, z, x, y, buf, cap);
    if (n == (size_t)-1) { s_srvFails++; return 0; }   /* neither answered */
    s_srvFails = 0;
    return n;
}

/* -------------------------------------------------------------- service */
/* What to do next: the newest request the card has not been asked for, else
 * the newest the server may have (only when a burst is on or may start). */
enum { PICK_NONE, PICK_CARD, PICK_NET };
static int pick(key_t_ &out, bool &netWanted)
{
    netWanted = false;
    key_t_ net = 0;
    bool haveNet = false;
    map_tiles_lock();
    for (int i = s_nwant - 1; i >= 0; --i) {
        key_t_ k = s_want[i];
        if (slotOf(k) >= 0) continue;
        if (s_sdOk && !missed(k)) { out = k; map_tiles_unlock(); return PICK_CARD; }
        if (!s_ssid[0] || failed(k)) continue;
        if (!haveNet) { net = k; haveNet = true; }
    }
    map_tiles_unlock();
    if (!haveNet) return PICK_NONE;
    netWanted = true;
    out = net;
    return PICK_NET;
}

/* One step of tile work, from the dashboard's tick on the shell loop: a piece
 * of a tile from the card, a tile from the server, or a step of a Wi-Fi join.
 * On the loop, not a task: the SPI bus is shared with the panel and the rest
 * of the card's users, all on the loop, and with a mode running (the
 * Detector's AP and web server) internal RAM has little room for more than
 * the decoder's stack (this IDF takes no PSRAM stacks). */
static uint8_t *s_buf;

/* Another job that needs the network (rid_faa.cpp: the FAA lookup): the
 * same Wi-Fi burst as the tiles, started for it when the map is not on
 * screen. job() runs once online, blocking (its own timeouts). */
static void (*s_job)(void);
static bool s_jobBurst;
static bool s_hold;                       /* ota_wifi.cpp: keep the Wi-Fi up (an update window) */
void map_net_hold(bool on)
{
    s_hold = on;
    if (!on && s_net) netEnd(BURST_GAP);
}
bool map_net_online(void) { return s_net && s_ns == NS_ONLINE; }
bool map_net_job(void (*job)(void))
{
    if (!s_mx) map_tiles_begin();
    if (!s_ssid[0] || !s_wifiOn || s_job) return false;
    s_job = job;
    return true;
}
bool map_net_busy(void) { return s_job != nullptr; }

static bool jobService(uint32_t now)
{
    if (!s_job) return false;
    if (!s_net) {
        if (ms_ahead(s_nextBurst, now, BURST_AHEAD_MAX) && !s_jobBurst) return false;   /* the tiles' gap: wait */
        s_jobBurst = true;
        if (!netBegin()) { s_job = nullptr; s_jobBurst = false; }
        return true;
    }
    if (!netJoined()) {
        if (!s_net) { s_job = nullptr; s_jobBurst = false; }  /* gave up joining */
        return true;
    }
    void (*j)(void) = s_job;
    s_job = nullptr;
    s_jobBurst = false;
    j();
    s_lastNet = millis();
    if (!s_active && !s_hold) netEnd(BURST_GAP);
    return true;
}

/* ---------------------------------------------------- download this area */
/* The last view and DL_DEEPER zooms under it, onto the card, a tile a step
 * while the map has nothing on screen to fetch. Bursts as for the map (the
 * mesh gets the radio back every BURST_MS), so it runs with MAP closed too. */
#define DL_DEEPER 2
#define DL_MAX    6000
static struct { bool on; int layer, z0, z; long x0, x1, y0, y1, x, y; uint32_t total, done, got, fail; } s_dl;

static long dlSpan(long a, int dz) { return a << dz; }

bool map_dl_start(void)
{
    if (!s_view.ok) return false;
    s_dl = {};
    s_dl.layer = s_view.layer;
    s_dl.z0 = s_view.z;
    s_dl.x0 = s_view.x0, s_dl.x1 = s_view.x1, s_dl.y0 = s_view.y0, s_dl.y1 = s_view.y1;
    for (int dz = 0; dz <= DL_DEEPER && s_dl.z0 + dz <= 19; ++dz) {
        uint32_t w = (uint32_t)(dlSpan(s_dl.x1 + 1, dz) - dlSpan(s_dl.x0, dz));
        uint32_t h = (uint32_t)(dlSpan(s_dl.y1 + 1, dz) - dlSpan(s_dl.y0, dz));
        s_dl.total += w * h;
    }
    if (s_dl.total > DL_MAX) s_dl.total = DL_MAX;
    s_dl.z = s_dl.z0;
    s_dl.x = s_dl.x0;
    s_dl.y = s_dl.y0;
    s_dl.on = true;
    s_version++;
    return true;
}
void map_dl_stop(void) { s_dl.on = false; s_version++; }
bool map_dl_active(void) { return s_dl.on; }
void map_dl_progress(uint32_t *done, uint32_t *total, uint32_t *got, uint32_t *fail)
{
    *done = s_dl.done, *total = s_dl.total, *got = s_dl.got, *fail = s_dl.fail;
}
bool map_view_known(void) { return s_view.ok; }

/* The next tile of the area; false when it is all done. */
static bool dlNext(int &z, long &x, long &y)
{
    if (!s_dl.on || s_dl.done >= s_dl.total) return false;
    z = s_dl.z, x = s_dl.x, y = s_dl.y;
    int dz = s_dl.z - s_dl.z0;
    if (++s_dl.x >= dlSpan(s_dl.x1 + 1, dz)) {
        s_dl.x = dlSpan(s_dl.x0, dz);
        if (++s_dl.y >= dlSpan(s_dl.y1 + 1, dz)) {
            if (++s_dl.z > s_dl.z0 + DL_DEEPER || s_dl.z > 19) { s_dl.z = s_dl.z0 + DL_DEEPER + 1; }
            dz = s_dl.z - s_dl.z0;
            s_dl.x = dlSpan(s_dl.x0, dz);
            s_dl.y = dlSpan(s_dl.y0, dz);
        }
    }
    return true;
}

/* One step: the card has it, or it comes down (a burst) and is kept there. */
static bool dlService(uint32_t now)
{
    if (!s_dl.on) return false;
    if (s_dl.done >= s_dl.total || !s_sdOk) {
        s_dl.on = false;
        s_version++;
        Serial.printf("OK mapdl done: %lu tiles, %lu downloaded, %lu failed\n", (unsigned long)s_dl.done,
                      (unsigned long)s_dl.got, (unsigned long)s_dl.fail);
        return false;
    }
    if (!s_net) {
        if (!s_ssid[0]) { s_dl.on = false; s_version++; return false; }
        int z;
        long x, y;
        int z0 = s_dl.z;
        long x0 = s_dl.x, y0 = s_dl.y;
        uint32_t d0 = s_dl.done;
        /* already on the card: count it without the radio */
        if (dlNext(z, x, y) && sdTile(s_dl.layer, z, x, y, s_buf, BUF_N)) { s_dl.done++; s_version++; return true; }
        s_dl.z = z0, s_dl.x = x0, s_dl.y = y0, s_dl.done = d0;    /* not there: ask again once online */
        if (!ms_ahead(s_nextBurst, now, BURST_AHEAD_MAX)) netBegin();
        return true;
    }
    if (!netJoined()) return true;
    if (now - s_burstAt > BURST_MS) { netEnd(BURST_GAP); return true; }
    int z;
    long x, y;
    if (!dlNext(z, x, y)) return true;
    if (!sdTile(s_dl.layer, z, x, y, s_buf, BUF_N)) {
        size_t n = netFetch(s_dl.layer, z, x, y, s_buf, BUF_N);
        s_lastNet = millis();
        if (n) { sdKeep(s_dl.layer, z, x, y, s_buf, n); s_dl.got++; }
        else s_dl.fail++;
    }
    s_dl.done++;
    s_version++;
    return true;
}

static map_tiles_perf_t s_perf;
void map_tiles_perf(map_tiles_perf_t *out, bool reset)
{
    s_perf.idx = s_idxReads, s_perf.idxUs = s_idxUs;
    s_perf.noRoom = s_dec.noRoom, s_perf.stackFree = s_dec.stackFree;
    s_perf.task = decHasTask();
    *out = s_perf;
    if (reset) {
        memset(&s_perf, 0, sizeof s_perf);
        s_idxReads = s_idxUs = 0;
        s_dec.noRoom = s_dec.stackFree = 0;
    }
}
static void perfAdd(uint32_t &n, uint32_t &sum, uint32_t &mx, uint32_t us)
{
    n++;
    sum += us;
    if (us > mx) mx = us;
}

bool map_card_spot(int *z, long *x, long *y)
{
    const char *lid = k_lid[map_layer()];
    int best = -1;
    shell_spi_lock();                         /* the packs stay as they are while they are read */
    for (int i = 0; i < s_npacks; ++i)
        if (!strcmp(s_packs[i].layer, lid) && (best < 0 || s_packs[i].n > s_packs[best].n)) best = i;
    bool ok = best >= 0 && s_sdOk;
    if (ok) {
        Pack &p = s_packs[best];
        uint64_t key = p.kmax;                /* its deepest zoom: the middle of the index entries there */
        const uint32_t ns = (p.n + PK_BLOCK - 1) / PK_BLOCK;
        const int zd = PACK_ZOOM(p.kmax);
        pack_middle_of(ns, zd, [&p](uint32_t b, uint64_t *k) { return sparseAt(p, b, k); }, &key);
        *z = zd;
        *x = (long)(key >> 24 & 0xffffff);
        *y = (long)(key & 0xffffff);
    }
    shell_spi_unlock();
    return ok;
}

/* A tile the decode task is done with: counted, and what it says of the card or the server kept. */
static void decHarvest(void)
{
    if (decState() != DEC_DONE) return;
    const key_t_ k = s_dec.k;
    const int layer = (int)(k >> 56), z = (int)(k >> 48 & 0xff);
    const long x = (long)(k >> 24 & 0xffffff), y = (long)(k & 0xffffff);
    perfAdd(s_perf.dec, s_perf.decUs, s_perf.decMax, s_dec.us);
    if (s_dec.ok && k_limg[layer] && s_dec.bright != map_opt(MO_BRIGHT)) {
        map_tiles_lock();                         /* BRIGHT moved while it decoded: again, as it is now */
        const int i = slotOf(k);
        if (i >= 0) s_cache[i].valid = false;
        map_tiles_unlock();
        s_version++;
    } else if (s_dec.ok && s_dec.net) {
        s_netGot++;
        sdKeep(layer, z, x, y, s_dec.buf, s_dec.n);
        for (int i = 0; i < s_nmiss; ++i)         /* the card has it now */
            if (s_miss[i] == k) s_miss[i] = ~0ULL;   /* no tile has this key */
    } else if (s_dec.ok) {
        s_cardGot++;
    } else if (s_dec.net) {
        s_netFail++;
        addFail(k);
    } else {
        addMiss(k);
        s_perf.miss++;
    }
    decSet(DEC_IDLE);
}

/* A tile coming off its pack, RD_STEP bytes a step of the loop (about 10 ms: the card gives 4 KB in
 * 4.7), so a frame is drawn between two, then to the decoder when that is free. The next one is read
 * while the decoder is on this one: two buffers, changed over as one is handed on. */
#define RD_STEP 8192
static struct {
    bool on;
    key_t_ k;
    int pack;                             /* -1: all of it is here already */
    uint32_t off, len, got;
    uint32_t us;                          /* the steps' time so far */
    uint8_t *buf;                         /* PSRAM, BUF_N */
} s_rd;

static bool rdWanted(key_t_ k)
{
    map_tiles_lock();
    bool w = false;
    for (int i = 0; i < s_nwant && !w; ++i) w = s_want[i] == k;
    map_tiles_unlock();
    return w;
}

/* One step of it: more of it read, or it handed to the decoder. True: something was done. */
static bool rdStep(void)
{
    if (!s_rd.on) return false;
    if (!rdWanted(s_rd.k)) { s_rd.on = false; return false; }   /* the map moved on */
    if (s_rd.got < s_rd.len) {
        const uint32_t t0 = micros();
        Pack &p = s_packs[s_rd.pack];
        const uint32_t n = min(s_rd.len - s_rd.got, (uint32_t)RD_STEP);
        shell_spi_lock();
        bool ok = rawOk(p);
        if (ok && walkAhead(p, s_rd.off + s_rd.got + n - 1)) {
            ok = rawRead(p, s_rd.off + s_rd.got, n, s_rd.buf + s_rd.got);
            if (ok) s_rd.got += n;
        } else ok = ok && p.raw == 1;         /* its chain read on, or it can't be read this way */
        shell_spi_unlock();
        if (!ok) {                            /* the old way, all of it at once */
            const key_t_ k = s_rd.k;
            s_rd.pack = -1;
            s_rd.got = s_rd.len = sdTile((int)(k >> 56), (int)(k >> 48 & 0xff), (long)(k >> 24 & 0xffffff),
                                         (long)(k & 0xffffff), s_rd.buf, BUF_N);
            if (!s_rd.len) { s_rd.on = false; addMiss(k); s_perf.miss++; return true; }
        }
        s_rd.us += micros() - t0;
        if (s_rd.got < s_rd.len) return true;
    }
    if (!decReady()) return false;            /* the decoder has one: this waits its turn */
    perfAdd(s_perf.card, s_perf.cardUs, s_perf.cardMax, s_rd.us);
    s_perf.bytes += s_rd.len;
    uint8_t *b = s_dec.buf;
    s_dec.buf = s_rd.buf;
    s_rd.buf = b;
    s_rd.on = false;
    decHand(s_rd.k, s_rd.len, false);
    return true;
}

static void rdForget(void) { s_rd.on = false; }

/* k's tile: its first piece read. */
static void rdStart(key_t_ k)
{
    if (!s_rd.buf && !(s_rd.buf = (uint8_t *)heap_caps_malloc(BUF_N, MALLOC_CAP_SPIRAM))) return;
    const int layer = (int)(k >> 56), z = (int)(k >> 48 & 0xff);
    const long x = (long)(k >> 24 & 0xffffff), y = (long)(k & 0xffffff);
    const uint32_t t0 = micros();
    uint32_t off = 0, len = 0;
    shell_spi_lock();
    const int i = packFind(0, layer, z, x, y, &off, &len);
    const bool raw = i >= 0 && len && len <= BUF_N && rawOk(s_packs[i]);
    shell_spi_unlock();
    if (raw) s_rd.pack = i, s_rd.off = off, s_rd.len = len, s_rd.got = 0;
    else {                                    /* a pack through FatFs, or a file of its own: all of it now */
        s_rd.pack = -1;
        s_rd.got = s_rd.len = sdTile(layer, z, x, y, s_rd.buf, BUF_N);
        if (!s_rd.len) { addMiss(k); s_perf.miss++; return; }
    }
    s_rd.on = true;
    s_rd.k = k;
    s_rd.us = micros() - t0;
    rdStep();
}

/* The packs' chains read on while the map has nothing to fetch, a piece of the FAT a step, so a tile
 * deep in a pack is found at once when the map gets there. */
static void packsWalk(void)
{
    if (!s_rawOn || !s_vol.ok || !s_active) return;
    for (int i = 0; i < s_npacks; ++i) {
        Pack &p = s_packs[i];
        if (p.raw != 1 || p.walked >= p.nclust) continue;
        if (!dmaBuf()) return;
        shell_spi_lock();
        walkAhead(p, (uint32_t)min((uint64_t)p.nclust * s_vol.csize * 512 - 1, (uint64_t)UINT32_MAX));
        shell_spi_unlock();
        return;
    }
}

/* `mapraw`: how the packs are read. */
static void rawState(void)
{
    int raw = 0, runs = 0;
    uint64_t walked = 0, all = 0;
    for (int i = 0; i < s_npacks; ++i) {
        const Pack &p = s_packs[i];
        if (p.raw != 1) continue;
        raw++;
        runs += p.nruns;
        walked += p.walked;
        all += p.nclust;
    }
    Serial.printf("OK mapraw %s: %d packs, %d off their sectors (%d runs, %d%% of their clusters read), %d through FatFs; "
                  "%lu sector reads, %lu failed\n",
                  s_rawOn ? "on" : "off", s_npacks, raw, runs, all ? (int)(walked * 100 / all) : 0, s_npacks - raw,
                  (unsigned long)s_rawReads, (unsigned long)s_rawErrs);
}

/* `mapraw check n`: n tiles at random from the packs, each read both ways as sdTile reads one (its
 * index block, then its JPEG) and compared, both timed. It never says which tiles. */
static void rawCheck(int n)
{
    n = constrain(n, 1, 40);
    if (!s_sdOk || !s_npacks) { Serial.println("ERR mapraw check: no packs"); return; }
    uint8_t *a = (uint8_t *)heap_caps_malloc(BUF_N, MALLOC_CAP_SPIRAM), *b = (uint8_t *)heap_caps_malloc(BUF_N, MALLOC_CAP_SPIRAM);
    uint8_t *ia = (uint8_t *)heap_caps_malloc(PK_BLOCK * PK_ENTRY, MALLOC_CAP_SPIRAM);
    uint8_t *ib = (uint8_t *)heap_caps_malloc(PK_BLOCK * PK_ENTRY, MALLOC_CAP_SPIRAM);
    uint32_t same = 0, diff = 0, unread = 0, fat = 0, raw = 0, walk = 0;
    uint64_t bytes = 0;
    if (a && b && ia && ib) {
        shell_spi_lock();
        for (int t = 0; t < n; ++t) {
            Pack &p = s_packs[esp_random() % s_npacks];
            const uint32_t at = esp_random() % p.n, b0 = at / PK_BLOCK, cnt = min((uint32_t)PK_BLOCK, p.n - b0 * PK_BLOCK);
            const uint32_t ioff = PK_HDR + b0 * PK_BLOCK * PK_ENTRY, ilen = cnt * PK_ENTRY;
            uint32_t t0 = micros();
            if (p.raw == 1 && dmaBuf()) walkTo(p, p.nclust - 1);   /* its chain read (once a card), not a tile's time */
            walk += micros() - t0;
            t0 = micros();
            bool ok = !fseek(p.f, (long)ioff, SEEK_SET) && fread(ia, 1, ilen, p.f) == ilen;
            const uint8_t *e = ia + (at - b0 * PK_BLOCK) * PK_ENTRY;
            const uint32_t off = rd32(e + 8), len = rd32(e + 12);
            ok = ok && len && len <= BUF_N && !fseek(p.f, (long)off, SEEK_SET) && fread(a, 1, len, p.f) == len;
            const uint32_t t1 = micros();
            ok = ok && p.raw == 1 && s_dma && rawRead(p, ioff, ilen, ib) && rawRead(p, off, len, b);
            const uint32_t t2 = micros();
            if (!ok) { unread++; continue; }
            if (memcmp(ia, ib, ilen) || memcmp(a, b, len)) diff++;
            else same++;
            fat += t1 - t0;
            raw += t2 - t1;
            bytes += len;
        }
        shell_spi_unlock();
    }
    free(a), free(b), free(ia), free(ib);
    if (!s_active) { free(s_dma); s_dma = nullptr; }
    const uint32_t got = same + diff;
    Serial.printf("%s mapraw check: %lu tiles read both ways, %lu the same, %lu different, %lu not read both ways; a tile "
                  "%.1f ms through FatFs, %.1f ms off its sectors (%.1f KB); the chains %.0f ms\n",
                  diff || !got ? "ERR" : "OK", (unsigned long)got, (unsigned long)same, (unsigned long)diff,
                  (unsigned long)unread, got ? fat / 1000.0f / got : 0.0f, got ? raw / 1000.0f / got : 0.0f,
                  got ? bytes / 1024.0f / got : 0.0f, walk / 1000.0f);
}

static void serviceStep(void);
void map_tiles_service(void)
{
    if (!s_mx) return;
    uint32_t t0 = micros();
    serviceStep();
    perfAdd(s_perf.calls, s_perf.callUs, s_perf.callMax, micros() - t0);
}

static void serviceStep(void)
{
    decHarvest();
    if (s_hold && s_net) return;              /* an update window holds the Wi-Fi: nothing else */
    if (jobService(millis())) return;
    if (!s_buf && !(s_buf = (uint8_t *)heap_caps_malloc(BUF_N, MALLOC_CAP_SPIRAM))) return;
    if (s_sdTask) return;
    sdSay();
    if (s_remount) {
        map_sd_ready();
        return;
    }
    uint32_t now = millis();
    if (s_net && ((!s_active && !s_dl.on) || now - s_burstAt > BURST_MS)) { netEnd(BURST_GAP); return; }
    if (s_net && !netJoined()) return;
    if (rdStep()) return;                     /* the tile coming off the card goes on first */
    key_t_ k;
    bool netWanted;
    int what = pick(k, netWanted);
    if (what == PICK_NONE && dlService(now)) return;   /* nothing on screen wants a tile: the download */
    if (s_net && !netWanted && !s_dl.on && now - s_lastNet > 1500) { netEnd(BURST_GAP); return; }
    if (what == PICK_NONE) { packsWalk(); return; }
    if (what == PICK_CARD) {
        if (!s_rd.on) rdStart(k);                 /* one read is waiting for the decoder: that goes first */
        return;
    }
    const int layer = (int)(k >> 56), z = (int)(k >> 48 & 0xff);
    const long x = (long)(k >> 24 & 0xffffff), y = (long)(k & 0xffffff);
    if (!decReady()) return;                      /* the decoder has one: this waits a step, the loop goes on */
    /* the server */
    if (!s_net) {
        if (s_active && !ms_ahead(s_nextBurst, now, BURST_AHEAD_MAX)) netBegin();
        return;
    }
    const size_t n = netFetch(layer, z, x, y, s_dec.buf, BUF_N);
    s_lastNet = millis();
    if (n) { decHand(k, n, true); return; }       /* kept on the card once it decodes (decHarvest) */
    s_netFail++;
    addFail(k);
    if (s_srvFails >= 3) {                        /* the server is not there */
        Serial.printf("[MAP] tile server %s not answering\n", s_host);
        netEnd(FAIL_GAP);
        s_ns = NS_SERVER;
        s_version++;
    }
}

void map_tiles_active(bool on)
{
    s_active = on;
    if (on) { __atomic_store_n(&s_dec.quit, false, __ATOMIC_RELEASE); return; }
    if (s_net) netEnd(BURST_GAP);                 /* MAP closed: the mesh gets its radio now */
    decStop();                                    /* and the radios the decoder's stack and the card's buffer */
    free(s_dma);
    s_dma = nullptr;
    map_tiles_lock();
    s_nwant = 0;                                  /* nothing on screen to fetch for */
    map_tiles_unlock();
}

void map_tiles_begin(void)
{
    if (s_mx) return;
    s_mx = xSemaphoreCreateMutex();
    loadConfig();
    s_ns = s_ssid[0] ? NS_IDLE : NS_OFF;
}

const char *map_wifi_ssid(void)
{
    if (!s_mx) map_tiles_begin();
    return s_ssid;
}
const char *map_tile_host(void) { return s_host; }
bool map_wifi_on(void)
{
    if (!s_mx) map_tiles_begin();
    return k_join && s_wifiOn;
}

void map_set_wifi_on(bool on)
{
    if (!s_mx) map_tiles_begin();
    s_wifiOn = on;
    Preferences p;
    if (p.begin(NVS_NS, false)) {
        p.putBool("wifiOn", on);
        p.end();
    }
    if (!on && s_net) netEnd(BURST_GAP);          /* off now: the burst ends, the mesh gets its radio */
    s_version++;
    Serial.printf("OK wifion %d\n", on ? 1 : 0);
}

const char *map_wifi_state(void)
{
    if (!s_wifiOn) return "SWITCHED OFF";
    switch (s_ns) {
        case NS_OFF: return s_ssid[0] ? "SAVED" : "NOT SET";
        case NS_IDLE: return "SAVED, IDLE";
        case NS_JOIN: return "JOINING";
        case NS_ONLINE: return s_net ? "ONLINE" : "JOINED";
        case NS_FAIL: return "JOIN FAILED";
        case NS_BUSY: return "RADIO BUSY";
        case NS_SERVER: return "NO TILE SERVER";
    }
    return "-";
}
const char *map_sd_state(void) { return s_sdState[0] ? s_sdState : "NOT READ YET"; }

bool map_tiles_none(void)
{
    return !(s_sdOk && (s_npacks || s_tilesDir)) && !(k_join && s_ssid[0]);   /* (a saved Wi-Fi brings none without k_join) */
}

uint16_t map_tiles_status(char *out, size_t n)
{
    int loading = 0;
    map_tiles_lock();
    for (int i = 0; i < s_nwant; ++i)
        if (slotOf(s_want[i]) < 0 && (!s_sdOk || !missed(s_want[i]) || (s_ssid[0] && !failed(s_want[i])))) loading++;
    map_tiles_unlock();
    const char *net = "";
    uint16_t c = C_DIM;
    switch (s_ns) {
        case NS_OFF: net = ""; break;
        case NS_IDLE: net = "  NET"; break;
        case NS_JOIN: net = "  JOINING WIFI"; c = C_YELLOW; break;
        case NS_ONLINE: net = s_net ? "  ONLINE" : "  NET"; c = s_net ? C_ACCENT : C_DIM; break;
        case NS_FAIL: net = "  WIFI FAILED"; c = C_RED; break;
        case NS_BUSY: net = "  RADIO BUSY"; c = C_YELLOW; break;
        case NS_SERVER: net = "  NO SERVER"; c = C_RED; break;
    }
    if (!k_join) net = "";
    if (loading && s_ns != NS_FAIL && s_ns != NS_SERVER && s_ns != NS_BUSY && (s_sdOk || s_net))
        snprintf(out, n, "%s  LOADING %d%s", s_sdState, loading, net);
    else
        snprintf(out, n, "%s%s", s_sdState, net);
    if (c == C_DIM && s_sdOk) c = C_CYAN;
    return c;
}

/* --------------------------------------------------------------- console */
bool map_console(const String &verb, const String &rest)
{
    if (verb == "mapdl") {                /* mapdl [stop]: the last map view and 2 zooms deeper onto the card */
        if (!s_mx) map_tiles_begin();
        if (rest == "stop") { map_dl_stop(); Serial.println("OK mapdl stopped"); return true; }
        if (!rest.length() && s_dl.on) {
            Serial.printf("OK mapdl %lu/%lu, %lu downloaded, %lu failed\n", (unsigned long)s_dl.done,
                          (unsigned long)s_dl.total, (unsigned long)s_dl.got, (unsigned long)s_dl.fail);
            return true;
        }
        if (!k_join) { Serial.println("ERR mapdl: the Recon does not join Wi-Fi; map packs go on the card from the computer"); return true; }
        if (!s_sdOk) { Serial.println("ERR mapdl: no card"); return true; }
        if (!s_ssid[0]) { Serial.println("ERR mapdl: no Wi-Fi set (wifi \"<ssid>\" <password>)"); return true; }
        if (!map_dl_start()) { Serial.println("ERR mapdl: open the MAP on the area first"); return true; }
        Serial.printf("OK mapdl %lu tiles, z%d-%d\n", (unsigned long)s_dl.total, s_dl.z0, s_dl.z0 + DL_DEEPER);
        return true;
    }
    if (verb == "wifion") {               /* wifion 0|1: the Recon joins its network (map tiles, the FAA) or never */
        String v = rest;
        v.trim();
        if (!k_join) { Serial.println("OK wifion 0 (the Recon does not join Wi-Fi: tiles from the card, drone lookups from the phone)"); return true; }
        if (v.length()) map_set_wifi_on(v != "0" && v != "off");
        else Serial.printf("OK wifion %d\n", map_wifi_on() ? 1 : 0);
        return true;
    }
    if (verb == "wifi") {                 /* wifi <ssid> <pass> | wifi "<ssid>" <pass> | wifi - | wifi (the network OTA over Wi-Fi uses) */
        if (!s_mx) map_tiles_begin();
        if (!rest.length()) {
            if (s_ssid[0]) Serial.printf("OK wifi \"%s\" (password %s), tile server %s\n", s_ssid, s_pass[0] ? "set" : "none", s_host[0] ? s_host : "none");
            else Serial.println("OK wifi none (set: wifi <ssid> <password>)");
            return true;
        }
        String ssid, pass;
        if (rest == "-") {
            ssid = "";
        } else if (rest[0] == '"') {
            int q = rest.indexOf('"', 1);
            if (q < 0) { Serial.println("ERR usage: wifi \"<ssid>\" <password>"); return true; }
            ssid = rest.substring(1, q);
            pass = rest.substring(q + 1);
        } else {
            int sp = rest.indexOf(' ');
            ssid = sp < 0 ? rest : rest.substring(0, sp);
            pass = sp < 0 ? String("") : rest.substring(sp + 1);
        }
        pass.trim();
        if (ssid.length() > 32 || pass.length() > 64 || (pass.length() && pass.length() < 8)) {
            Serial.println("ERR ssid 1-32 characters, password 8-64 (or none for an open network)");
            return true;
        }
        Preferences p;
        if (!p.begin(NVS_NS, false)) { Serial.println("ERR nvs"); return true; }
        p.putString("ssid", ssid);
        p.putString("pass", pass);
        p.end();
        map_tiles_lock();
        strlcpy(s_ssid, ssid.c_str(), sizeof(s_ssid));
        strlcpy(s_pass, pass.c_str(), sizeof(s_pass));
        s_apCh = 0;
        s_nextBurst = millis();
        s_ns = s_ssid[0] ? NS_IDLE : NS_OFF;
        for (int i = 0; i < FAIL_N; ++i) s_fail[i].ms = 0;
        map_tiles_unlock();
        if (ssid.length()) Serial.printf("OK wifi \"%s\" saved (password not shown); MAP fetches missing tiles from the internet%s%s\n", s_ssid, s_host[0] ? " and " : "", s_host);
        else Serial.println("OK wifi cleared: MAP uses the card only");
        return true;
    }
    if (verb == "maphost") {              /* maphost [host[:port]] */
        if (!s_mx) map_tiles_begin();
        if (rest.length()) {
            if (rest.length() >= sizeof(s_host) || rest.indexOf(' ') >= 0 || rest.indexOf('/') >= 0) {
                Serial.println("ERR usage: maphost <host[:port]> (a tile server on your network, e.g. 192.168.1.50:5077)");
                return true;
            }
            Preferences p;
            if (p.begin(NVS_NS, false)) { p.putString("host", rest); p.end(); }
            map_tiles_lock();
            strlcpy(s_host, rest.c_str(), sizeof(s_host));
            for (int i = 0; i < FAIL_N; ++i) s_fail[i].ms = 0;
            s_nextBurst = millis();
            if (s_ns == NS_SERVER) s_ns = NS_IDLE;
            map_tiles_unlock();
        }
        Serial.printf("OK maphost %s\n", s_host[0] ? s_host : "none (MAP asks the internet alone)");
        return true;
    }
    if (verb == "maphome") {              /* maphome <lat> <lon> [zoom] | maphome - */
        if (!s_mx) map_tiles_begin();
        Preferences p;
        if (rest == "-") {
            s_hz = 0;
            if (p.begin(NVS_NS, false)) { p.putInt("hz", 0); p.end(); }
            Serial.println("OK maphome cleared");
            return true;
        }
        double la = 0, lo = 0;
        int z = 15;
        if (sscanf(rest.c_str(), "%lf %lf %d", &la, &lo, &z) < 2 || fabs(la) > 85 || fabs(lo) > 180 || z < 2 || z > 20) {
            if (rest.length() || !s_hz) { Serial.println("ERR usage: maphome <lat> <lon> [zoom 2-20] (- clears)"); return true; }
            Serial.printf("OK maphome %.6f %.6f z%d\n", s_hlat, s_hlon, s_hz);
            return true;
        }
        s_hlat = la;
        s_hlon = lo;
        s_hz = z;
        if (p.begin(NVS_NS, false)) { p.putDouble("hlat", la); p.putDouble("hlon", lo); p.putInt("hz", z); p.end(); }
        Serial.printf("OK maphome %.6f %.6f z%d (where MAP opens with no positions)\n", la, lo, z);
        return true;
    }
    if (verb == "mapraw") {               /* mapraw [0|1|check [n]]: packs read off their sectors, or through FatFs */
        if (rest == "0" || rest == "1") {
            s_rawOn = rest == "1";
            idxForget();
        } else if (rest.startsWith("check")) {
            rawCheck(rest.length() > 5 ? rest.substring(5).toInt() : 12);
            return true;
        }
        rawState();
        return true;
    }
    if (verb == "mapperf") {              /* mapperf [reset]: the MAP's frames and the tiles' work since the last reset */
        dash_map_perf(rest == "reset");
        return true;
    }
    if (verb == "mapgo") {                /* the MAP on a spot the card has tiles for (testing from USB): the zoom, never where */
        int z;
        long x, y;
        if (!map_card_spot(&z, &x, &y)) { Serial.println("ERR mapgo: no map pack of this layer on the card"); return true; }
        dash_open(DV_MAP);
        dash_map_goto(z, (x + 0.5) * MT_TILE, (y + 0.5) * MT_TILE);
        Serial.printf("OK mapgo z%d\n", z);
        return true;
    }
    if (verb == "mapfill") {              /* mapfill <n>: made-up devices about the MAP's middle, for its timing; 0: gone */
        int n = rest.length() ? rest.toInt() : 0;
        int got = dash_map_testfill(n < 0 ? 0 : n);
        Serial.printf("OK mapfill %d made-up devices on the MAP\n", got);
        return true;
    }
    if (verb == "mapdrive") {             /* mapdrive <m/s> [course]: the MAP as if this Recon drove, for FOLLOW's timing; 0: over */
        float mps = 0, crs = 90;
        sscanf(rest.c_str(), "%f %f", &mps, &crs);
        dash_map_drive(constrain(mps, 0.0f, 100.0f), crs);
        Serial.printf("OK mapdrive %.0f m/s on the MAP alone\n", constrain(mps, 0.0f, 100.0f));
        return true;
    }
    if (verb == "mapopen") {              /* the dashboard on MAP (testing from USB) */
        dash_open(DV_MAP);
        Serial.println("OK mapopen");
        return true;
    }
    if (verb == "shot") { shell_screenshot(); return true; }
    /* UI testing from USB: drive the screen without a finger, then `shot`. */
    if (verb == "uitap" || verb == "uihold") {
        int x = -1, y = -1;
        sscanf(rest.c_str(), "%d %d", &x, &y);
        if (x < 0 || y < 0 || x >= LCD_W || y >= LCD_H) { Serial.println("ERR usage: uitap <x> <y>"); return true; }
        shell_inject_touch(verb == "uitap" ? TOUCH_TAP : TOUCH_HOLD, x, y);
        Serial.printf("OK %s %d %d\n", verb.c_str(), x, y);
        return true;
    }
    if (verb == "uiglass") {
        if (rest.length()) {
            if (rest.length() != 1 || rest[0] < '0' || rest[0] > '3') {
                Serial.println("ERR usage: uiglass [0-3]");
                return true;
            }
            shell_glass_orientation_set(rest[0] - '0');
        }
        Serial.printf("OK uiglass %d %s mode=%d frames=%lu render_us=%lu\n", shell_glass_orientation(),
#if defined(RB_DOOM) && RB_DOOM
                      app_game_display()==1 ? "LEVEL MAP" : app_game_display()==2 ? "GAME" :
#endif
                      shell_glass_app() ? shell_glass_app() : shell_glass_mode()==2 ? "ALERTS" : shell_glass_mode()==3 ? "CLOCK" : "MIRROR", shell_glass_mode(),
                      (unsigned long)shell_glass_frames(), (unsigned long)shell_glass_render_us());
        return true;
    }
    if (verb == "uiswipe") {
        int ev = rest == "l" ? TOUCH_SWIPE_LEFT : rest == "r" ? TOUCH_SWIPE_RIGHT : rest == "d" ? TOUCH_SWIPE_DOWN : rest == "u" ? TOUCH_SWIPE_UP : -1;
        if (ev < 0) { Serial.println("ERR usage: uiswipe l|r|d|u"); return true; }
        shell_inject_touch(ev, LCD_W / 2, LCD_H / 2);
        Serial.printf("OK uiswipe %s\n", rest.c_str());
        return true;
    }
    if (verb == "uipinch") {              /* uipinch <x> <y> <in|out> [px]: two fingers, as the controller reports them */
        int x = -1, y = -1, px = 60;
        char dir[8] = "";
        sscanf(rest.c_str(), "%d %d %7s %d", &x, &y, dir, &px);
        bool in = !strcmp(dir, "in");
        if (x < 0 || y < 0 || x >= LCD_W || y >= LCD_H || (!in && strcmp(dir, "out")) || px < 4 || px > 220) {
            Serial.println("ERR usage: uipinch <x> <y> <in|out> [px 4-220, default 60: one zoom step]");
            return true;
        }
        if (!shell_inject_pinch(x, y, in, px)) {
            Serial.println(shell_touch_ok() ? "ERR uipinch: a touch is in progress" : "ERR uipinch: no touch screen");
            return true;
        }
        Serial.printf("OK uipinch %d %d %s %d\n", x, y, in ? "in" : "out", px);
        return true;
    }
    if (verb == "uidrag") {               /* uidrag <x0> <y0> <x1> <y1>: one finger along, then lifted */
        int x0 = -1, y0 = -1, x1 = -1, y1 = -1;
        sscanf(rest.c_str(), "%d %d %d %d", &x0, &y0, &x1, &y1);
        if (x0 < 0 || y0 < 0 || x1 < 0 || y1 < 0 || x0 >= LCD_W || x1 >= LCD_W || y0 >= LCD_H || y1 >= LCD_H) {
            Serial.println("ERR usage: uidrag <x0> <y0> <x1> <y1> (a finger from one point to the other)");
            return true;
        }
        if (!shell_inject_drag(x0, y0, x1, y1)) {
            Serial.println(shell_touch_ok() ? "ERR uidrag: a touch is in progress" : "ERR uidrag: no touch screen");
            return true;
        }
        Serial.printf("OK uidrag %d %d %d %d\n", x0, y0, x1, y1);
        return true;
    }
    if (verb == "uibtn") {                /* uibtn top|bottom [press|double|hold [ms]]: as a finger would */
        char which[8] = "", kind[8] = "press";
        int ms = 1200;
        sscanf(rest.c_str(), "%7s %7s %d", which, kind, &ms);
        int w = !strcmp(which, "top") ? 0 : !strcmp(which, "bottom") ? 1 : -1;
        int k = !strcmp(kind, "press") ? 0 : !strcmp(kind, "double") ? 1 : !strcmp(kind, "hold") ? 2 : -1;
        if (w < 0 || k < 0) {
            Serial.println("ERR usage: uibtn top|bottom [press|double|hold [ms, default 1200]]");
            return true;
        }
        if (!shell_inject_button(w, k, ms)) { Serial.println("ERR uibtn: that button is still being pressed"); return true; }
        Serial.printf("OK uibtn %s %s\n", which, kind);
        return true;
    }
    if (verb == "uiscreen") {             /* uiscreen [on|off]: the screen, as the top button held on the main menu */
        if (rest == "on" || rest == "off") shell_screen_set(rest == "on");
        else if (rest.length()) { Serial.println("ERR usage: uiscreen [on|off]"); return true; }
        Serial.printf("OK screen %s\n", shell_screen_on() ? "on" : "off");
        return true;
    }
    if (verb == "uialert") {              /* uialert drone|det TEXT: the bottom bar's ticker, a preview (ui_bar.h) */
        String r = rest;
        r.trim();
        int sp = r.indexOf(' ');
        String k = sp < 0 ? r : r.substring(0, sp), t = sp < 0 ? String("") : r.substring(sp + 1);
        k.toLowerCase();
        if (k != "drone" && k != "det") { Serial.println("ERR usage: uialert drone|det TEXT"); return true; }
        ui_bar_alert_preview(k == "drone" ? 1 : 2, t.c_str());
        Serial.printf("OK uialert %s %s\n", k.c_str(), t.c_str());
        return true;
    }
    if (verb == "uiopen") {
        int n = -1;
        char what[8] = "";
        sscanf(rest.c_str(), "%7s %d", what, &n);
        if (!strcmp(what, "home")) shell_home();
        else if (!strcmp(what, "app") && n >= 0 && n < APP_COUNT) shell_launch(n);
        else if (!strcmp(what, "blue") && n >= 0) blue_open(n);
        else if (!strcmp(what, "dash") && n >= 0) dash_open(n);
        else { Serial.println("ERR usage: uiopen home | app <n> | blue <n> | dash <view>"); return true; }
        Serial.printf("OK uiopen %s\n", rest.c_str());
        return true;
    }
    if (verb == "maplayer") {             /* maplayer [n | name] */
        String r = rest;
        r.trim();
        if (r.length()) {
            int l = -1;
            if (isdigit((unsigned char)r[0])) l = r.toInt();
            for (int i = 0; i < MT_SHOWN && l < 0; ++i)
                if (r.equalsIgnoreCase(k_lname[i]) || r.equalsIgnoreCase(k_lid[i])) l = i;
            if (l < 0 || l >= MT_SHOWN) { Serial.println("ERR maplayer: sat dark"); return true; }
            map_set_layer(l);
        }
        Serial.printf("OK maplayer %d %s\n", map_layer(), k_lid[map_layer()]);
        return true;
    }
    if (verb == "mapopt") {               /* mapopt [name value] */
        String r = rest;
        r.trim();
        int sp = r.indexOf(' ');
        if (sp > 0) {
            String nm = r.substring(0, sp), v = r.substring(sp + 1);
            v.trim();
            int o = -1;
            for (int i = 0; i < MO_N; ++i)
                if (nm.equalsIgnoreCase(k_oname[i])) o = i;
            if (o < 0) { Serial.println("ERR mapopt: bright follow tracks pilots nodes drones labels acc scale wd open"); return true; }
            map_set_opt(o, v.toInt());
        }
        Serial.print("MAPOPT {");
        for (int i = 0; i < MO_N; ++i) Serial.printf("%s\"%s\":%d", i ? "," : "", k_oname[i], map_opt(i));
        Serial.printf(",\"layer\":\"%s\"}\n", k_lid[map_layer()]);
        return true;
    }
    if (verb == "mapsd") {                /* mount the card again (one put in since boot) */
        map_sd_remount();
        Serial.println("OK mapsd: mounting the card");
        return true;
    }
    if (sdfmt_console(verb, rest)) return true;   /* sdfmt [yes]: what card is in; formats it (sd_fmt.cpp) */
    if (verb == "map") {
        if (!s_mx) map_tiles_begin();
        int cached = 0;
        map_tiles_lock();
        for (auto &c : s_cache) cached += c.valid;
        map_tiles_unlock();
        static const char *const ns[] = { "off", "idle", "joining", "online", "join failed", "radio busy", "server down" };
        Serial.printf("OK map %s: %s, %lu tiles in packs; layer %s; wifi \"%s\" %s; server %s; %d decoded; "
                      "%lu from card, %lu from server, %lu failed, %u bursts; PSRAM free %u KB, internal %u KB, loop stack min %u B\n",
                      s_sdOk ? "card" : "no card", s_sdState, (unsigned long)s_sdTiles, map_layer_name(map_layer()), s_ssid,
                      ns[s_ns < 7 ? s_ns : 0], s_host[0] ? s_host : "none", cached, (unsigned long)s_cardGot, (unsigned long)s_netGot,
                      (unsigned long)s_netFail, (unsigned)s_bursts,
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                      (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
        return true;
    }
    return false;
}

/* The card for the capture files (mode_ctl.cpp): mounted now if it was not
 * yet. Shell loop only; file I/O on it holds shell_spi_lock. */
bool map_sd_ready(void)
{
    while (s_sdTask) delay(2);                    /* (the start's: who would not wait asks map_sd_busy first) */
    if (s_remount) {
        s_remount = false;
        s_nmiss = s_missAt = 0;                   /* a new card: ask it again */
        sdMount();
        s_version++;
    }
    sdSay();
    return s_sdOk;
}

uint32_t map_sd_gen(void) { return s_sdGen; }

static bool s_taken, s_after;             /* the formatter has the card (map_sd_take); a mount asked for meanwhile */
void map_sd_remount(void)
{
    if (!s_mx) map_tiles_begin();
    if (s_taken) s_after = true;
    else s_remount = true;
}

/* FatFs keeps the free count once it has it (the card's FSInfo), so this reads nothing
 * after the first time. */
bool map_sd_space(uint64_t *total, uint64_t *freeb)
{
    if (!s_sdOk || !s_card) return false;
    BYTE pdrv = ff_diskio_get_pdrv_card(s_card);
    if (pdrv == 0xff) return false;
    char drv[3] = { (char)('0' + pdrv), ':', 0 };
    FATFS *fs = nullptr;
    DWORD fre = 0;
    shell_spi_lock();
    FRESULT r = f_getfree(drv, &fre, &fs);
    shell_spi_unlock();
    if (r != FR_OK || !fs) return false;
#if FF_MAX_SS != FF_MIN_SS
    uint64_t cl = (uint64_t)fs->csize * fs->ssize;
#else
    uint64_t cl = (uint64_t)fs->csize * FF_MAX_SS;
#endif
    *total = (uint64_t)(fs->n_fatent - 2) * cl;
    *freeb = (uint64_t)fre * cl;
    return true;
}

/* ------------------------------------------------ the card for the formatter (sd_fmt.cpp) */
void map_sd_take(const char *state)
{
    if (!s_mx) map_tiles_begin();
    if (!s_taken) {
        s_after = s_remount;              /* asked for already: once it is given back */
        s_remount = false;
        map_sd_ready();                   /* (one under way ends first) */
    }
    if (s_sdOk) {
        shell_spi_lock();
        sdUnmount();
        s_sdGen++;                        /* files of that mount are gone: whoever kept one looks here, the bus held */
        shell_spi_unlock();
    }
    if (state) {
        if (!s_taken) {                   /* the tiles read off it too */
            map_tiles_lock();
            for (auto &c : s_cache) c.valid = false;
            map_tiles_unlock();
            s_tilesDir = false;
            s_version++;
        }
        snprintf(s_sdState, sizeof(s_sdState), "%s", state);
    }
    s_taken = true;
}

void map_sd_give(bool mount)
{
    s_taken = false;
    if (mount || s_after) s_remount = true;
    s_after = false;
}

bool map_sd_taken(void) { return s_taken; }
int map_sd_in(void) { return s_sdOk ? 2 : !strcmp(s_sdState, "CARD NOT FAT32") ? 1 : 0; }
void *map_sd_card(void) { return s_sdOk ? s_card : nullptr; }

bool map_sd_used(uint64_t *used, int *fat)
{
    const BYTE pdrv = s_sdOk && s_card ? ff_diskio_get_pdrv_card(s_card) : 0xff;
    if (pdrv == 0xff) return false;
    const char drv[4] = { (char)('0' + pdrv), ':', '/', 0 };
    FF_DIR d;
    bool ok = false;
    shell_spi_lock();
    if (f_opendir(&d, drv) == FR_OK) {    /* (nothing read for it: the way to the volume's own count) */
        const FATFS *fs = d.obj.fs;
        const DWORD all = fs->n_fatent - 2;
        *fat = fs->fs_type == FS_FAT32 ? 32 : 16;
        ok = fs->free_clst <= all;
        if (ok) *used = (uint64_t)(all - fs->free_clst - (fs->fs_type == FS_FAT32 && fs->free_clst < all)) * fs->csize * 512;
        f_closedir(&d);
    }
    shell_spi_unlock();
    return ok;
}
