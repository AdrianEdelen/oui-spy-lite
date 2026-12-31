/**
 * map_tiles.h - map tiles under the dashboard's MAP view (app_dash.cpp).
 *
 * 256 x 256 slippy-map tiles (Web Mercator z/x/y), JPEG, from:
 *   1. the microSD card (on the LCD's SPI bus), FAT32, mounted at /sd:
 *        /sd/maps/*.pak                map packs, up to 32 (home-dashboard/
 *                                      tilepack.py builds them)
 *        /sd/tiles/<layer>/z/x/y[.jpg] tiles kept from the network (the
 *                                      Tab5's cache layout: one card does both)
 *        /sd/tiles/z/x/y.jpg           plain slippy tiles, for any layer
 *   2. the internet, straight over the Recon's Wi-Fi (`wifi`): satellite from
 *      Esri World Imagery, dark from Esri's dark grey canvas (HTTPS; like
 *      every layer here, no key, token or account);
 *   3. the home dashboard's tile server (`maphost`; /tiles/<layer>/z/x/y,
 *      plain HTTP on the LAN).
 * The network is used in a short burst: the radio is borrowed from the mesh
 * (rbmesh_radio_borrow), the missing tiles come down and are kept on the
 * card, and the mesh gets its channel back. Bursts only while MAP is on
 * screen, at most one per 15 s.
 * Decoded tiles stay in PSRAM (a small LRU). The card and the network run a
 * step at a time from the shell loop (map_tiles_service), the JPEG decode on a
 * task of its own while MAP is on screen (on the loop when internal RAM has no
 * room for it); the map only ever draws what is decoded.
 */
#pragma once

#include <Arduino.h>

#define MT_TILE 256
/* The phone app's layers (tiles.dart; JPEG ones, no keys): SAT is Esri World
 * Imagery at every zoom, as in the app. */
enum { MT_SAT, MT_DARK, MT_TOPO, MT_STREET, MT_USGS, MT_USGSTOPO, MT_LAYERS };
/* The layers offered: satellite (the card, the internet) and dark. Topo, street and the
 * USGS ones stay in the tables but are not offered: the Recon's own HTTPS fetch fails
 * today (too little internal RAM for TLS) and the dashboard serves only sat and dark.
 * Raise this when they work again. */
#define MT_SHOWN 2
const char *map_layer_name(int layer);   /* "SAT", "DARK", "TOPO", "STREET", "USGS SAT", "USGS TOPO" */
int map_layer_max(int layer);            /* the source's deepest zoom; deeper is over-zoomed */
/* Whose pictures a layer shows, for the map's credit. Esri's terms want "Powered by Esri"
 * and the service's sources with its tiles (USGS's are public domain, its credit a
 * courtesy). The map's corner has room for the name; the MAP DATA card (a tap on it) has
 * the rest. */
const char *map_layer_credit(int layer); /* "Esri", "USGS" */
const char *map_layer_sources(int layer);/* the service's own copyright text */
bool map_layer_esri(int layer);
int map_layer(void);                     /* the layer shown (kept in NVS) */
void map_set_layer(int layer);

void map_tiles_begin(void);              /* once: config; the card is mounted on the first service */
void map_tiles_active(bool on);          /* MAP is on screen: downloads allowed (off ends a burst) */
void map_tiles_service(void);
#if defined(RB_DOOM) && RB_DOOM
/* The decoded tiles' memory given back (2 MB when all 16 are there), for a module that needs it: the MAP
 * reads them off the card again when it is next opened. Shell loop only, the MAP not on screen. False: a
 * tile is still being decoded, ask again in a moment. */
bool map_tiles_let_go(void);
#endif
bool map_tiles_none(void);
bool map_net_job(void (*job)(void));    /* run job once on Wi-Fi (a burst of its own); false: no Wi-Fi set or one waits */
bool map_net_busy(void);
void map_net_hold(bool on);               /* keep the burst open (Wi-Fi update window); off ends it */
bool map_net_online(void);
/* DOWNLOAD THIS AREA: the last map view and 2 zooms deeper onto the card,
 * in the background over Wi-Fi (`mapdl [stop]`). */
bool map_view_known(void);
bool map_dl_start(void);                 /* false: no map view yet */
void map_dl_stop(void);
bool map_dl_active(void);
void map_dl_progress(uint32_t *done, uint32_t *total, uint32_t *got, uint32_t *fail);
bool map_wifi_on(void);                  /* SETTINGS > WI-FI > CONNECT (console wifion 0|1) */
void map_set_wifi_on(bool on);
const char *map_wifi_ssid(void);         /* the saved network, "" none (never the password) */
const char *map_wifi_state(void);        /* "NOT SET" "SAVED, IDLE" "JOINING" "ONLINE" ... */
const char *map_tile_host(void);
const char *map_sd_state(void);          /* "CARD 2 PACKS", "NO CARD", "CARD NOT READY" (it answers and does not start) ... */               /* no card with tiles and no Wi-Fi set: nothing to draw a map from */            /* one step of tile work: call from the shell loop */

/* One frame of the map: lock, frame, ask for its tiles, unlock. map_tile
 * gives the decoded tile (256 x 256 RGB565 in the panel's byte order) or
 * nullptr, and then the tile is fetched; peek only looks (a tile it gives is
 * drawn, so it is the last the cache lets go). The pointers stay valid until
 * unlock. */
void map_tiles_lock(void);
void map_tiles_unlock(void);
void map_tiles_frame(void);              /* forget the last frame's requests */
const uint16_t *map_tile(int layer, int z, long x, long y);
const uint16_t *map_tile_peek(int layer, int z, long x, long y);
uint32_t map_tiles_version(void);        /* changes when a tile arrives */

/* The tiles' work, for `mapperf` (app_dash.cpp): map_tiles_service's calls and how long each held the
 * shell loop, each tile's read off the card (on the loop) and its decode (on the decode task, or the
 * loop when there was no room for it: noRoom) in us, since the last reset. */
typedef struct {
    uint32_t calls, callUs, callMax;
    uint32_t card, cardUs, cardMax;          /* tiles read off the card */
    uint32_t bytes;                          /* their JPEGs */
    uint32_t idx, idxUs;                     /* index blocks read off the card for them */
    uint32_t dec, decUs, decMax;             /* tiles decoded into the cache */
    uint32_t miss;                           /* tiles the card does not have */
    uint32_t noRoom, stackFree;              /* decoded on the loop; the task's least free stack (bytes) */
    bool task;                               /* the decode task is there */
} map_tiles_perf_t;
void map_tiles_perf(map_tiles_perf_t *out, bool reset);
/* A tile the card has for the layer shown (testing from USB, `mapgo`): about the middle of its
 * biggest pack, at that pack's deepest zoom; false: none. */
bool map_card_spot(int *z, long *x, long *y);

/* A few words for the map's corner (where tiles come from, what is
 * loading), and their colour. */
uint16_t map_tiles_status(char *out, size_t n);

/* Where the map opens with no positions (`maphome`); false = not set. */
bool map_home(double *lat, double *lon, int *z);

/* The microSD card, mounted now if it was not yet (shell loop only; hold
 * shell_spi_lock around file I/O under /sd). False = no card. */
bool map_sd_ready(void);
/* The card log (sd_log.cpp): a count that changes with every mount (files of an
 * older mount are gone), a mount again at the next map_sd_ready (`mapsd`), and the
 * mounted card's size and free space in bytes (false: none). */
uint32_t map_sd_gen(void);
void map_sd_remount(void);
/* The start's mount, on a task of its own (shell.cpp lcd_init, once, the bus just set up and the card's CS high); busy
 * while it lasts, and map_sd_ready waits for it. */
void map_sd_start(void);
bool map_sd_busy(void);
/* Before it, the app stick's start (app_stick.cpp): the card and no more. No packs are opened and nothing is written. */
void map_sd_alone(void);
bool map_sd_space(uint64_t *total, uint64_t *freeb);
/* The formatter (sd_fmt.cpp) has the card from take to give: every file on it closed, unmounted, and
 * map_sd_ready false to all who ask, as with no card in. state: the words map_sd_state has meanwhile (again to
 * change them); NULL: a short look at a card that is not mounted, everything stays as it says. mount: mounted
 * again at the next map_sd_ready. Shell loop only. */
void map_sd_take(const char *state);
void map_sd_give(bool mount);
bool map_sd_taken(void);
int map_sd_in(void);                     /* 2 mounted, 1 a card is in that is not FAT32, 0 none */
void *map_sd_card(void);                 /* the mounted card (an sdmmc_card_t), NULL: none */
bool map_sd_used(uint64_t *used, int *fat);   /* bytes its files take; false: it does not say without a long count. fat: 32, 16 */

/* MAP options (NVS, SETTINGS > MAPS > MAP OPTIONS, the map's OPT block,
 * `mapopt [name value]`):
 *   BRIGHT  0-4  satellite brightness lift (0 = as the imagery comes)
 *   FOLLOW  0/1  keep the map centred on this Recon's GPS
 *   TRACKS PILOTS NODES DRONES LABELS ACC SCALE  0/1  what is drawn
 *   WD      0 off, 1 all, 2 Wi-Fi, 3 BLE, 4 Zigbee: wardriven devices, where heard strongest
 *   OPEN    0/1  wardrive Wi-Fi: open networks only */
enum { MO_BRIGHT, MO_FOLLOW, MO_TRACKS, MO_PILOTS, MO_NODES, MO_DRONES, MO_LABELS, MO_ACC, MO_SCALE, MO_WD, MO_OPEN, MO_N };
int map_opt(int o);
void map_set_opt(int o, int v);          /* clamped; BRIGHT redecodes the imagery */
int map_opt_max(int o);
const char *map_opt_name(int o);         /* "BRIGHT" ... */

/* Console verbs: wifi, maphost, maphome, map, mapsd, sdfmt, maplayer, mapopt. True = handled. */
bool map_console(const String &verb, const String &rest);
