/**
 * app_live.cpp - LIVE: the stream of everything, like the phone app's LIVE.
 *
 * Newest first, streaming in from the top and filling the screen:
 *   - every detection from every node (DETECTOR, FLOCK, AXEOFF hits);
 *   - every drone (Remote ID) and 5.8 GHz video found or lost (FPV);
 *   - every device the wardriver hears: Wi-Fi, BLE, Zigbee (802.15.4);
 *   - every PCAP / BLE SNIFF frame, and the all-radio CAPTURE's packets.
 * One row per device, sitting where it first came in (newest arrivals on
 * top) and updating in place (X12 = heard 12 times), so nothing jumps; FPV
 * one row per channel, gone a minute after its video was lost. A row: age, radio (WIFI BLE
 * ZB RID FPV), what it is, RSSI; under it the address (or alias / operator)
 * and the node that heard it.
 *
 * Header: tap the left half for the filter (ALL, BLE, WIFI, ZIGBEE, DRONES,
 * the app's segments; a swipe left / right does the same), the right half
 * for the sort (NEW = newest first, RSSI = strongest first, NAME, RADIO).
 *
 * Scrolling: drag the list up / down. Away from the top the list holds
 * still (a snapshot) and the header counts what came in since (+N NEW);
 * back at the top it streams again. USR2 pages down, USR1 jumps to the top.
 * Any sort but NEW holds the list too (rows would jump about otherwise).
 *
 * A tap on a row opens everything about it (drones with their FAA record,
 * detections with who heard them); NAME IT (header, right) names it on the
 * keyboard (`alias`, linked with the phone app's names); a tap on the
 * header's left half, a swipe right or a button goes back. One too long for
 * the screen has pages (the bar's dots): a tap on it, a swipe left or USR2
 * turns them, a swipe right goes back a page.
 *
 * Hold one finger still on the list to cycle its five sizes, once a second.
 *
 * One accent, white text, light grey second lines; red only for a new alert,
 * a drone up or video found.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_heap_caps.h>

#include "apps.h"
#include "glass_list.h"
#include "det_kind.h"
#include "launcher.h"
#include "rb_capture.h"
#include "rb_dash.h"
#include "rb_live.h"
#include "map_tiles.h"
#include "map_points.h"
#include "rb_mesh.h"
#include "rid_faa.h"
#include "ui_pages.h"
#include "shell.h"
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_zoom.h"
#include "app_stick.h"
#include "car_mode.h"
#include "rb_out_redirect.h"   /* last: Serial is the console (USB checked, the phone, MCP) */

#define LIST_Y (UI_GY0 + 1)                    /* the rows, under the header: 22 .. 146 */
#define LIST_ROOM (UI_BODY_H - LIST_Y)         /* 125: under the last row, the bottom bar */
#define ROW_H  25                              /* zoomed out (level 0): 5 rows */
#define ITEMS  120
#define PER_SRC 96                             /* rows read from each source (before one-per-device) */

enum { F_ALL, F_BLE, F_WIFI, F_ZB, F_DRONES, F_N };
static const char *const k_fname[F_N] = { "ALL", "BLE", "WIFI", "ZIGBEE", "DRONES" };
enum { S_NEW, S_RSSI, S_NAME, S_RADIO, S_N };
static const char *const k_sname[S_N] = { "NEW", "RSSI", "NAME", "RADIO" };

enum { K_DET, K_DRONE, K_FPV, K_WD, K_PKT, K_CAP, K_DEV };
enum { R_WIFI, R_BLE, R_ZB, R_RID, R_FPV };

/* Every device heard lately, per radio, kept here (live_service, always
 * running): the sources' rings are short and BLE adverts several a second
 * would push every Wi-Fi and Zigbee row out of them. */
#define DEV_N 64
enum { V_WD, V_PKT, V_CAP };
struct Dev {
    char addr[24];
    char name[33];
    char type[14];
    uint8_t radio, ch, via;
    int8_t rssi;
    uint16_t len, seen;
    bool isNew;
    uint32_t first, last;
    char node[7];           /* the mesh node that heard it last ("" this one) */
};
static Dev *s_dev;                        /* PSRAM: [3 radios][DEV_N] */
static uint32_t s_seqWd, s_seqPkt, s_seqCap;

static Dev *devFind(int radio, const char *addr)
{
    Dev *t = s_dev + radio * DEV_N, *old = t;
    for (int i = 0; i < DEV_N; ++i) {
        if (t[i].seen && !strcmp(t[i].addr, addr)) return &t[i];
        if (!t[i].seen) { old = &t[i]; break; }
        if ((int32_t)(t[i].last - old->last) < 0) old = &t[i];
    }
    memset(old, 0, sizeof *old);                     /* a new one, or the longest silent goes */
    strlcpy(old->addr, addr, sizeof old->addr);
    old->radio = (uint8_t)radio;
    old->first = millis();
    return old;
}

static void devSeen(int radio, const char *addr, const char *name, const char *type, uint8_t ch, int8_t rssi,
                    uint16_t len, uint8_t via, bool isNew, uint32_t ms, const char *node = "")
{
    if (!addr || !addr[0] || radio > 2) return;
    Dev *d = devFind(radio, addr);
    strlcpy(d->node, node ? node : "", sizeof d->node);
    if (name && name[0]) strlcpy(d->name, name, sizeof d->name);
    if (type && type[0]) strlcpy(d->type, type, sizeof d->type);
    d->ch = ch;
    d->rssi = rssi;
    d->len = len;
    d->via = via;
    d->isNew |= isNew;
    d->last = ms;
    if (d->seen < 65535) d->seen++;
}

/* From the shell's service tick, whatever is on screen. */
void live_service(void)
{
    if (!s_dev) {
        s_dev = (Dev *)heap_caps_calloc(3 * DEV_N, sizeof(Dev), MALLOC_CAP_SPIRAM);
        if (!s_dev) return;
    }
    static RbLiveRow r;
    for (int ring = 0; ring < 2; ++ring) {
        int rid = ring ? RBL_WD : RBL_MODE;
        uint32_t &last = ring ? s_seqWd : s_seqPkt;
        uint32_t seq = rb_live_seq(rid);
        int fresh = (int)(seq - last), cnt = rb_live_count(rid);
        if (fresh > cnt) fresh = cnt;
        for (int i = fresh - 1; i >= 0; --i) {
            if (!rb_live_get(rid, i, &r)) continue;
            int radio = r.kind == RBL_K_BLE ? 1 : r.kind == RBL_K_154 ? 2 : 0;
            devSeen(radio, r.src[0] ? r.src : r.bssid, r.name, r.type, r.ch, r.rssi, r.len, ring ? V_WD : V_PKT,
                    ring && (r.flags & RBL_F_NEW), r.ms, ring && (r.flags & RBL_F_MESH) ? r.dst : "");
        }
        last = seq;
    }
    uint32_t cs = rb_cap_seq();
    int fresh = (int)(cs - s_seqCap);
    if (fresh > 32) fresh = 32;
    RbCapRow c;
    for (int i = fresh - 1; i >= 0; --i) {
        if (!rb_cap_row(i, &c)) continue;
        int radio = c.r == 3 ? 1 : c.r == 2 ? 2 : 0;
        devSeen(radio, c.addr, c.name, c.t, c.ch, c.rssi, c.len, V_CAP, false, c.ms);
    }
    s_seqCap = cs;
    map_points_service();                            /* wardriven devices onto the MAP */
    faa_service();                                   /* drones' makers, over Wi-Fi (rid_faa.cpp) */
    if (map_dl_active()) map_tiles_service();        /* DOWNLOAD THIS AREA keeps going with MAP closed */
    extern void ota_wifi_service(void);
    ota_wifi_service();                              /* a Wi-Fi update window (ota_wifi.cpp) */
    extern void mic_live_service(void);
    mic_live_service();                              /* the phone's ROTOR MIC view (mic.cpp) */
}

/* Console verbs of the Recon screen: alias (linked with the phone app's
 * names: every change prints ALIAS {...}; `alias list` gives them all),
 * dash list (the DASH screen's newest catches), theme (ui_theme.cpp), otawifi
 * (ota_wifi.cpp), mic (mic.cpp) and faa (rid_faa.cpp). */
bool recon_console(const String &verb, const String &rest)
{
    if (verb == "alias" && rest == "list") {         /* every name, paced (rb_dash.cpp) */
        dash_alias_list();
        return true;
    }
    if (verb == "dash") {                            /* dash list: the DASH ring, paced (rb_dash.cpp) */
        if (rest == "list") dash_det_list();
        else Serial.println("ERR usage: dash list");
        return true;
    }
    if (verb == "alias") {                           /* alias <mac> <name|-> */
        int sp = rest.indexOf(' ');
        String mac = sp > 0 ? rest.substring(0, sp) : rest, name = sp > 0 ? rest.substring(sp + 1) : String("");
        mac.trim();
        name.trim();
        if (mac.length() < 12) { Serial.println("ERR usage: alias <mac> <name> (- clears), alias list"); return true; }
        if (name == "-") name = "";
        if (!dash_set_alias(mac.c_str(), name.c_str())) Serial.println("ERR alias: the list is full");
        return true;
    }
    extern bool ui_theme_console(const String &verb, const String &rest);
    if (ui_theme_console(verb, rest)) return true;
    extern bool temp_console(const String &verb, const String &rest);
    if (temp_console(verb, rest)) return true;        /* tempunit: F or C on the screen (temp_unit.cpp) */
    extern bool rb_mcp_console(const String &verb, const String &rest);
    if (rb_mcp_console(verb, rest)) return true;
    extern bool rb_crash_console(const String &verb, const String &rest);
    if (rb_crash_console(verb, rest)) return true;
    extern bool ota_wifi_console(const String &verb, const String &rest);
    if (ota_wifi_console(verb, rest)) return true;
    extern bool mic_console(const String &verb, const String &rest);
    if (mic_console(verb, rest)) return true;
    extern bool haptic_console(const String &verb, const String &rest);
    if (haptic_console(verb, rest)) return true;      /* vib: the vibration motor (haptic.cpp) */
    extern bool shell_boot_console(const String &verb, const String &rest);
    if (shell_boot_console(verb, rest)) return true;  /* boot: the boot's timeline, the chime's timing (shell.cpp) */
    extern bool neo_led_console(const String &verb, const String &rest);
    if (neo_led_console(verb, rest)) return true;     /* led: the lights' brightness (neo_led.cpp) */
    extern bool torch_console(const String &verb, const String &rest);
    if (torch_console(verb, rest)) return true;       /* torch: FLASHLIGHT, the back light (app_flashlight.cpp) */
    extern bool freedriver_console(const String &verb, const String &rest);
    if (freedriver_console(verb, rest)) return true;    /* net: FREEDRIVER, open networks that reach the internet (freedriver.cpp) */
    extern bool siggen_console(const String &verb, const String &rest);
    if (siggen_console(verb, rest)) return true;      /* siggen: the C5 as a signal generator (app_siggen.cpp) */
    extern bool talk_console(const String &verb, const String &rest);
    if (talk_console(verb, rest)) return true;        /* talk: push to talk over the mesh (talk.cpp) */
    extern bool piezo_voice_console(const String &verb, const String &rest);
    if (piezo_voice_console(verb, rest)) return true; /* voice: what TALK hears, out of the beeper; the bench's (piezo_voice.cpp) */
    extern bool chat_console(const String &verb, const String &rest);
    if (chat_console(verb, rest)) return true;        /* chat: encrypted text over the mesh (chat.cpp) */
    extern bool skey_console(const String &verb, const String &rest);
    if (skey_console(verb, rest)) return true;        /* skey: the fleet key by sound (skey_link.cpp) */
    extern bool sensors_console(const String &verb, const String &rest);
    if (sensors_console(verb, rest)) return true;     /* grove: the Grove port, its serial unit's messages (sensors.cpp) */
    extern bool usblink_console(const String &verb, const String &rest);
    if (usblink_console(verb, rest)) return true;     /* usblink: a mesh detect on the display's USB-C (usb_host_link.cpp) */
    if (car_mode_console(verb, rest)) return true;    /* carmode: the phone app on a car's radio (car_mode.cpp) */
#if RB_APP_STICK
    if (app_stick_console(verb, rest)) return true;   /* appstick: the phone app to a car's radio (app_stick.cpp) */
#endif
    extern bool presence_console(const String &verb, const String &rest);
    if (presence_console(verb, rest)) return true;    /* tracker: the radars' rates, the motion tracker's drawing (app_presence.cpp) */
    return faa_console(verb, rest);
}

/* A copy of each row (the sources' rings move on; a held list must not). */
struct Item {
    uint32_t ms;                          /* last heard */
    uint32_t first;                       /* first heard: where its row sits (rows stay put) */
    uint8_t kind, radio;
    int8_t rssi;
    char key[24];                         /* what NAME sorts by */
    char addr[24];                        /* one row per device: its address (or ID) */
    uint16_t seen;                        /* sightings folded into this row */
    union {
        DashDet det;
        DashDrone dr;
        FpvEvent fpv;
        RbLiveRow row;
        RbCapRow cap;
        Dev dev;
    } u;
};

static Item *s_items, *s_tmp;             /* PSRAM */
#define TMP_N (5 * PER_SRC + DASH_DRONES + 16)
static int s_n, s_filter, s_sort, s_top;
static uint32_t s_ver = ~0u, s_drawMs, s_newest;
static int s_new;
static int s_detail = -1;
static char s_aliasMac[24];                 /* the device the keyboard names */
static bool s_dragging;
static int s_dragTop, s_dx0, s_dy0, s_dx, s_dy;
static uint32_t s_dragMs;
static int s_level = 2;                    /* the list's zoom, for the session */

// Two compact single-line layouts, then the original three two-line layouts.
static uz_rows_t rowsAt(void)
{
    if (s_level < 2) {
        const int rows = s_level ? 6 : 8, size = s_level + 2;
        return {s_level, size, LIST_ROOM / rows, rows, 0, (LIST_ROOM / rows - 5 * size) / 2 - 1};
    }
    const ui_zoom_t zoom = {(int8_t)(s_level - 2)};
    return uz_rows(&zoom, 2, ROW_H, 2, LIST_ROOM, true);
}

static bool keep(int radio)
{
    switch (s_filter) {
        case F_BLE: return radio == R_BLE;
        case F_WIFI: return radio == R_WIFI;
        case F_ZB: return radio == R_ZB;
        case F_DRONES: return radio == R_RID || radio == R_FPV;
        default: return true;
    }
}

static int by_ms(const void *a, const void *b)
{
    int32_t d = (int32_t)(((const Item *)b)->ms - ((const Item *)a)->ms);
    return d > 0 ? 1 : d < 0 ? -1 : 0;
}
/* NEW: by first heard, so a device seen again updates in place, never jumps */
static int by_first(const void *a, const void *b)
{
    int32_t d = (int32_t)(((const Item *)b)->first - ((const Item *)a)->first);
    return d > 0 ? 1 : d < 0 ? -1 : by_ms(a, b);
}
static int by_sort(const void *a, const void *b)
{
    const Item *x = (const Item *)a, *y = (const Item *)b;
    int r = 0;
    if (s_sort == S_RSSI) r = (y->rssi ? y->rssi : -127) - (x->rssi ? x->rssi : -127);
    else if (s_sort == S_NAME) r = strcmp(x->key, y->key);
    else if (s_sort == S_RADIO) r = x->radio - y->radio;
    return r ? r : by_ms(a, b);
}

static int liveRadio(uint8_t k) { return k == RBL_K_BLE ? R_BLE : k == RBL_K_154 ? R_ZB : R_WIFI; }
static int capRadio(uint8_t r) { return r == 3 ? R_BLE : r == 2 ? R_ZB : R_WIFI; }

static void setAddr(Item &it, const char *a)
{
    snprintf(it.addr, sizeof it.addr, "%c%s", '0' + it.kind, a ? a : "");
    it.seen = 1;
}

static void setKey(Item &it, const char *a, const char *b)
{
    const char *k = a && a[0] ? a : b ? b : "";
    int i = 0;
    for (; k[i] && i < (int)sizeof(it.key) - 1; ++i) it.key[i] = (k[i] >= 'a' && k[i] <= 'z') ? k[i] - 32 : k[i];
    it.key[i] = 0;
}

static int gather(Item *out, int cap)
{
    int n = 0;
    if (keep(R_RID)) {
        DashDrone *dr[DASH_DRONES];
        int nd = dash_drones(dr);
        for (int k = 0; k < nd && n < cap; ++k) {
            Item &it = out[n++];
            it.ms = dr[k]->last, it.first = dr[k]->first, it.kind = K_DRONE, it.radio = R_RID, it.rssi = dr[k]->rssi, it.u.dr = *dr[k];
            setKey(it, dr[k]->id, dr[k]->mac);
            setAddr(it, dr[k]->mac);
        }
    }
    if (keep(R_FPV)) {
        /* one row per channel, its newest found / lost; a channel lost over a
         * minute ago is gone (the receiver hops: old ones are noise) */
        FpvEvent e;
        for (int k = 0; k < 16 && n < cap && fpv_event_get(k, &e); ++k) {
            if (!e.lock && millis() - e.ms > 60000) continue;
            Item &it = out[n++];
            it.ms = it.first = e.ms, it.kind = K_FPV, it.radio = R_FPV, it.rssi = 0, it.u.fpv = e;
            setKey(it, e.ch, NULL);
            setAddr(it, e.ch);
        }
    }
    int nt = dash_det_count();
    for (int i = 0, took = 0; i < nt && took < PER_SRC && n < cap; ++i) {
        const DashDet *x = dash_det_at(i);
        if (!x || !keep(x->wifi ? R_WIFI : R_BLE)) continue;
        Item &it = out[n++];
        it.ms = x->ms, it.kind = K_DET, it.radio = x->wifi ? R_WIFI : R_BLE, it.rssi = x->rssi, it.u.det = *x;
        const DashDev *dv = dash_dev(x->mac);
        it.first = dv ? dv->first : x->ms;
        setKey(it, x->desc, x->mac);
        setAddr(it, x->mac);
        took++;
    }
    if (s_dev) {
        for (int radio = 0; radio < 3; ++radio) {
            if (!keep(radio == 1 ? R_BLE : radio == 2 ? R_ZB : R_WIFI)) continue;
            const Dev *t = s_dev + radio * DEV_N;
            for (int i = 0; i < DEV_N && n < cap; ++i) {
                if (!t[i].seen) continue;
                Item &it = out[n++];
                it.ms = t[i].last, it.first = t[i].first, it.kind = K_DEV, it.radio = radio == 1 ? R_BLE : radio == 2 ? R_ZB : R_WIFI;
                it.rssi = t[i].rssi, it.u.dev = t[i];
                setKey(it, t[i].name, t[i].addr);
                setAddr(it, t[i].addr);
                it.seen = t[i].seen;
            }
        }
    }
    qsort(out, n, sizeof(Item), by_ms);
    /* one row per device: the newest sighting stays, the rest add to its count
     * (BLE adverts several a second would bury every Wi-Fi and Zigbee row) */
    int m = 0;
    for (int i = 0; i < n; ++i) {
        int k = 0;
        while (k < m && strcmp(out[k].addr, out[i].addr)) k++;
        if (k < m) {
            if (out[k].kind != K_DEV && out[k].seen < 9999) out[k].seen++;
            continue;
        }
        if (m != i) out[m] = out[i];
        m++;
    }
    n = m;
    /* rows sit by first heard (newest arrivals on top) and update in place */
    qsort(out, n, sizeof(Item), by_first);
    return n;
}

static bool alloc(void)
{
    if (!s_items) s_items = (Item *)heap_caps_malloc(sizeof(Item) * ITEMS, MALLOC_CAP_SPIRAM);
    if (!s_tmp) s_tmp = (Item *)heap_caps_malloc(sizeof(Item) * TMP_N, MALLOC_CAP_SPIRAM);
    return s_items && s_tmp;
}

static bool held(void) { return s_top > 0 || s_detail >= 0 || s_sort != S_NEW; }

/* Streaming: the newest, fresh. Held: the snapshot stays, only the count of
 * what is newer than its newest row moves. force = take a new snapshot. */
static void collect(bool force)
{
    if (!alloc()) { s_n = 0; return; }
    int n = gather(s_tmp, TMP_N);
    if (force || !held()) {
        s_n = n < ITEMS ? n : ITEMS;
        memcpy(s_items, s_tmp, sizeof(Item) * s_n);
        s_newest = s_n ? s_tmp[0].first : 0;
        s_new = 0;
        if (s_sort != S_NEW) qsort(s_items, s_n, sizeof(Item), by_sort);
    } else {
        int k = 0;
        while (k < n && (int32_t)(s_tmp[k].first - s_newest) > 0) k++;
        s_new = k;
    }
}

static uint32_t live_ver(void)
{
    return dash_version() ^ (rb_live_seq(RBL_WD) * 2654435761u) ^ (rb_live_seq(RBL_MODE) * 40503u) ^
           (fpv_event_seq() * 97u) ^ (rb_cap_seq() * 7919u);
}

static void age(char *o, size_t n, uint32_t ms)
{
    uint32_t a = (millis() - ms) / 1000;
    if (a < 60) snprintf(o, n, "%luS", (unsigned long)a);
    else if (a < 3600) snprintf(o, n, "%luM", (unsigned long)(a / 60));
    else snprintf(o, n, "%luH", (unsigned long)(a / 3600));
}

static const char *radioTag(int r)
{
    static const char *const t[] = { "WIFI", "BLE", "ZB", "RID", "FPV" };
    return t[r];
}

/* The kind of device a row is: its tag, and the tag's colour: the theme's accent, red only for
 * an alert (an ALPR camera). Wi-Fi: an AP (beacons, probe answers) or a client; BLE: a tracker by
 * its name; detections by what matched. */
static bool has(const char *s, const char *w) { return s && strcasestr(s, w); }
static void kindOf(const Item &it, const char **tag, uint16_t *col)
{
    *tag = radioTag(it.radio);
    *col = C_ACCENT;
    const char *type = nullptr, *name = nullptr;
    switch (it.kind) {
    case K_DRONE: case K_FPV: return;
    case K_DET: {
        const DashDet &d = it.u.det;
        /* what caught it first (det_kind.h), then its description for the older catches */
        if (d.kind & DK_AXON) *tag = "AXON";
        else if (d.kind & DK_FLOCK) { *tag = "ALPR"; *col = C_RED; }
        else if (d.kind & DK_TRACKER) *tag = "TRK";
        else if (d.kind & DK_MESHT) *tag = "LORA";     /* a Meshtastic node */
        else if (has(d.desc, "flock") || has(d.desc, "alpr") || has(d.desc, "penguin") || has(d.desc, "raven")) { *tag = "ALPR"; *col = C_RED; }
        else if (has(d.desc, "axon") || has(d.desc, "body") || has(d.desc, "taser")) *tag = "AXON";
        else if (d.type == 5 || has(d.desc, "meta") || has(d.desc, "ray-ban") || has(d.desc, "glasses")) *tag = "META";
        else if (has(d.desc, "airtag") || has(d.desc, "tile") || has(d.desc, "smarttag") || has(d.desc, "tracker")) *tag = "TRK";
        else *tag = "DET";
        return;
    }
    case K_WD: case K_PKT: type = it.u.row.type; name = it.u.row.name; break;
    case K_DEV: type = it.u.dev.type; name = it.u.dev.name; break;
    default: type = it.u.cap.t; name = it.u.cap.name; break;
    }
    if (it.radio == R_WIFI) {
        if (has(type, "PROBE-REQ") || has(type, "DATA") || has(type, "ASSOC") || has(type, "AUTH") || has(type, "STA")) *tag = "STA";
        else *tag = "AP";
    } else if (it.radio == R_BLE && (has(name, "airtag") || has(name, "tile") || has(name, "smarttag") || has(name, "find my") || has(name, "chipolo")))
        *tag = "TRK";
}

static void upper(char *s)
{
    for (; *s; ++s)
        if (*s >= 'a' && *s <= 'z') *s -= 32;
}

/* alt: who in fewer letters, for a row too narrow for it whole (the detail has every word) */
static void describe(const Item &it, char *what, size_t wn, uint16_t *wc, char *who, size_t hn, char *alt, size_t an,
                     char *node, size_t nn)
{
    char self[7];
    rbmesh_self_id(self);
    *wc = C_WHITE;
    alt[0] = 0;
    snprintf(node, nn, "THIS");
    switch (it.kind) {
    case K_DET: {
        const DashDet &d = it.u.det;
        snprintf(what, wn, "%s", d.desc[0] ? d.desc : dash_type_code(d.type));
        if (d.isNew) *wc = C_RED;
        const char *al = dash_alias(d.mac);
        snprintf(who, hn, "%s", al[0] ? al : d.mac);
        snprintf(alt, an, "%s", d.mac);
        if (strcmp(d.node, self)) snprintf(node, nn, "%s", dash_node_name(d.node));
        break;
    }
    case K_DRONE: {
        const DashDrone &d = it.u.dr;
        snprintf(what, wn, "%s", d.id[0] ? d.id : d.mac);
        if (millis() - d.last < DASH_LIVE_MS) *wc = C_RED;
        const FaaRec *f = faa_get(d.id);
        const char *al = dash_alias(d.mac);
        if (al[0]) snprintf(who, hn, "%s", al);
        else if (f && f->state == FAA_FOUND) snprintf(who, hn, "%s %s", f->make, f->model);
        else snprintf(who, hn, "%s", d.op[0] ? d.op : d.mac);
        snprintf(alt, an, "%s", !al[0] && f && f->state == FAA_FOUND && f->model[0] ? f->model : d.mac);
        if (strcmp(d.node, self)) snprintf(node, nn, "%s", dash_node_name(d.node));
        break;
    }
    case K_FPV: {
        const FpvEvent &e = it.u.fpv;
        snprintf(what, wn, "%s %u %s", e.ch, e.mhz, e.lock ? "VIDEO" : "LOST");
        if (e.lock) *wc = C_RED;
        snprintf(who, hn, "5.8 GHZ VIDEO %u%%", e.level);
        break;
    }
    case K_WD:
    case K_PKT: {
        const RbLiveRow &e = it.u.row;
        if (it.kind == K_WD) snprintf(what, wn, "%s%s", e.name[0] ? e.name : e.type, e.flags & RBL_F_NEW ? " NEW" : "");
        else snprintf(what, wn, "%s%s%s", e.type, e.name[0] ? " " : "", e.name);
        snprintf(who, hn, "%s", e.src[0] ? e.src : e.bssid);
        break;
    }
    case K_DEV: {
        const Dev &e = it.u.dev;
        const char *al = dash_alias(e.addr);
        snprintf(what, wn, "%s%s", al[0] ? al : e.name[0] ? e.name : e.type, e.isNew && millis() - e.first < 60000 ? " NEW" : "");
        snprintf(who, hn, "%s", e.addr);
        if (e.node[0]) snprintf(node, nn, "%s", dash_node_name(e.node));   /* heard by another node, over the mesh */
        break;
    }
    default: {
        const RbCapRow &e = it.u.cap;
        snprintf(what, wn, "%s%s%s", e.t, e.name[0] ? " " : "", e.name);
        snprintf(who, hn, "%s", e.addr);
        break;
    }
    }
    if (!alt[0]) snprintf(alt, an, "%s", who);
    upper(what);
}

// Reuse the selected filter, sort order and scroll position on Glass.
bool live_glass_list(GlassList &out)
{
    if (s_detail>=0) return false;
    out.title=s_filter==F_ALL ? "LIVE" : k_fname[s_filter];
    out.count=s_n;
    for (int i=0;i<2 && s_top+i<s_n;++i) {
        const Item &it=s_items[s_top+i];
        GlassRow &r=out.rows[i];
        const char *name=nullptr;
        if (it.kind==K_DEV) name=it.u.dev.name;
        else if (it.kind==K_WD || it.kind==K_PKT) name=it.u.row.name;
        else if (it.kind==K_CAP) name=it.u.cap.name;
        if (!name || !*name) {
            char who[64],alt[40],node[40];
            uint16_t color;
            describe(it,r.name,sizeof r.name,&color,who,sizeof who,alt,sizeof alt,node,sizeof node);
            if (!*r.name || (name && *it.addr)) strlcpy(r.name,it.addr,sizeof r.name);
        } else strlcpy(r.name,name,sizeof r.name);
        strlcpy(r.tag,radioTag(it.radio),sizeof r.tag);
        r.rssi=it.rssi;
        r.seen=it.ms;
    }
    return true;
}

static void header(ui_canvas_t *c, const char *page, bool list)
{
    uc_fill(c, 0, 0, LCD_W, UI_HDR_H, C_BLACK);
    uc_text(c, UI_SAFE_X, 4, "LIVE", 2, C_CYAN);
    int x = UI_SAFE_X + shell_text_w("LIVE", 2) + 10;
    uc_text(c, x, 4, page, 2, C_TITLE);
    if (list) {
        char r[32];
        if (held()) {
            snprintf(r, sizeof r, "+%d NEW  %s", s_new, k_sname[s_sort]);
            uc_text_r(c, LCD_W - UI_SAFE_X, 4, r, 2, C_YELLOW);
        } else {
            snprintf(r, sizeof r, "SORT %s", k_sname[s_sort]);
            uc_text_r(c, LCD_W - UI_SAFE_X, 4, r, 2, s_sort == S_NEW ? C_DIM : C_TITLE);
        }
    }
}

/* A row's columns at each zoom level: the age, the kind's tag, what it is,
 * the second line. Level 0 is the row as it always was. Closer in, the
 * second line starts at the left edge; at the last level the age moves down
 * there, in place of the count and the node (the detail has them). */
static const struct { int16_t age, tag, what, who; } k_cols[UZ_LEVELS] = {
    { 8, 44, 84, 44 },
    { 8, 62, 122, 8 },
    { -1, 8, 80, 8 },
};
static_assert(UZ_LEVELS == 3, "a column set per zoom level");

/* The largest size from s down to 2 that t fits in w px; 0 when none does (never size 1). */
static int fitSize(const char *t, int s, int w)
{
    for (; s >= 2; --s)
        if (shell_text_w(t, s) <= w) return s;
    return 0;
}

/* t on two lines at size s, the first w1 px wide and the second w2: broken
 * between words, or (hard) where the first is full. False when two lines are
 * not enough. b is empty when t fits on the first. */
static bool twoLines(const char *t, int s, int w1, int w2, bool hard, char *a, char *b, size_t n)
{
    int len = (int)strlen(t), p1 = (w1 + s) / (4 * s), p2 = (w2 + s) / (4 * s);
    b[0] = 0;
    if (len <= p1) {
        strlcpy(a, t, n);
        return true;
    }
    int cut = p1, next = p1;
    if (!hard) {                                  /* the last space the first line reaches */
        cut = -1;
        for (int i = p1; i > 0 && cut < 0; --i)
            if (t[i] == ' ') cut = i;
        if (cut < 0) return false;
        next = cut;
        while (t[next] == ' ') ++next;
        while (cut > 0 && t[cut - 1] == ' ') --cut;
        if (!cut) return false;
    }
    if (len - next > p2 || cut >= (int)n) return false;
    memcpy(a, t, cut);
    a[cut] = 0;
    strlcpy(b, t + next, n);
    return true;
}

/* Right-aligned on a row's second line in left px: the first of the texts
 * that fits, a size smaller if it must (never under 2); none: left out. */
static void rightPart(ui_canvas_t *c, int y, int s, int left, const char *t0, const char *t1)
{
    const char *o[2] = { t0, t1 };
    for (int k = 0; k < 2; ++k) {
        int ns = o[k] && o[k][0] ? fitSize(o[k], s, left) : 0;
        if (ns) {
            uc_text_r(c, LCD_W - 10, y + 5 * (s - ns), o[k], ns, C_DIM);
            return;
        }
    }
}

static void drawList(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    header(c, k_fname[s_filter], true);
    const uz_rows_t m = rowsAt();
    const int s = m.s, l1 = uz_line_y(&m, 1, 0), l2 = uz_line_y(&m, 13, 1);
    const auto &cl = k_cols[s_level < 2 ? s_level : s_level - 2];
    for (int k = 0; k < m.rows; ++k) {
        int i = s_top + k;
        if (i >= s_n) break;
        const Item &it = s_items[i];
        int y = LIST_Y + k * m.row_h;
        if (k) uc_fill(c, UI_SAFE_X, y - 1, LCD_W - 2 * UI_SAFE_X, 1, C_DARK);
        char t[12], what[48], who[64], alt[40], node[40], v[8];
        uint16_t wc;
        describe(it, what, sizeof what, &wc, who, sizeof who, alt, sizeof alt, node, sizeof node);
        age(t, sizeof t, it.ms);
        if (cl.age >= 0) uc_text(c, cl.age, y + l1, t, s, C_DIM);
        const char *tag;
        uint16_t kc;
        kindOf(it, &tag, &kc);                     /* the theme's, red only for an alert; no bar down the side */
        uc_text(c, cl.tag, y + l1, tag, s, kc);
        int rx = LCD_W - 10;                       /* what ends clear of the RSSI */
        if (it.rssi) {
            snprintf(v, sizeof v, "%d", it.rssi);
            uc_text_r(c, LCD_W - 10, y + l1, v, s, C_WHITE);
            rx -= shell_text_w(v, s) + 2 * s;
        }
        if (s_level < 2) {
            uc_text_w(c, cl.what, y + l1, what, s, wc, rx - cl.what);
            continue;
        }
        char nd[48];
        if (cl.age < 0) snprintf(nd, sizeof nd, "%s", t);
        else if (it.seen > 1) snprintf(nd, sizeof nd, "X%u %s", it.seen, node);
        else snprintf(nd, sizeof nd, "%s", node);
        const char *nd1 = cl.age >= 0 && it.seen > 1 ? node : nullptr;   /* the node alone, if the count crowds it */
        /* what whole: on its line, else on both at the row's size (a size smaller if
         * it must), its second line under it or from the row's left; broken inside a
         * word only when no size can break it between words. The address then waits
         * for the detail. Every what (47 letters at most) fits in two at size 2. */
        char a[UI_WRAP_LEN] = "", b[UI_WRAP_LEN] = "";
        int ws = 0, x2 = cl.what;
        for (int hard = 0; hard < 2 && !ws; ++hard)
            for (int z = s; z >= 2 && !ws; --z)
                for (int p = 0; p < 2 && !ws; ++p) {
                    x2 = p ? cl.who : cl.what;
                    if (twoLines(what, z, rx - cl.what, LCD_W - 10 - x2, hard, a, b, sizeof a)) ws = z;
                }
        if (!ws) continue;
        uc_text(c, cl.what, y + l1 + 5 * (s - ws), a, ws, wc);
        if (b[0]) {
            uc_text(c, x2, y + l2 + 5 * (s - ws), b, ws, wc);
            rightPart(c, y + l2, s, LCD_W - 10 - x2 - shell_text_w(b, ws) - 4 * s, nd, nd1);
            continue;
        }
        /* the address whole (a size smaller only if alone it would not fit, else
         * its short form), then the node or the age in what it leaves */
        const int avail = LCD_W - 10 - cl.who;
        const char *w2 = who;
        int hs = fitSize(who, s, avail);
        if (!hs) hs = fitSize(w2 = alt, s, avail);
        if (hs) uc_text(c, cl.who, y + l2 + 5 * (s - hs), w2, hs, C_DIM);
        rightPart(c, y + l2, s, avail - (hs ? shell_text_w(w2, hs) : 0) - 4 * s, nd, nd1);
    }
    if (!s_n) {
        uc_text_c(c, 0, LCD_W, LIST_Y + 38, "NOTHING YET", 2, C_WHITE);
        uc_text_c(c, 0, LCD_W, LIST_Y + 56, "START A MODULE, WARDRIVE OR CAPTURE", 2, C_DIM);
    }
    ui_bar_dots(F_N, s_filter);                                     /* the filters, a swipe apart */
    ui_push_all();
}

/* ------------------------------------------------------------- the detail */
/* A dim label, its value beside it and wrapped under itself: nothing is cut.
 * More lines than the room above the bar: pages (the bar's dots), turned by a
 * tap on them, a swipe or USR2. */
#define DL_Y0  (UI_GY0 + 2)
#define DL_DY  14
#define DL_N   ((UI_BODY_H - 10 - DL_Y0) / DL_DY + 1)   /* 9 a page, the last ending at 144 */
#define DL_VX  112
#define DL_MAX 32
struct DLine { const char *label; char text[UI_WRAP_LEN]; uint8_t n; };
/* The lines and the room to lay them out (3.5 KB) in PSRAM, made on the first detail: internal RAM
 * is the Bluetooth controller's. */
struct DlMem { DLine dl[DL_MAX]; char l[DL_MAX][UI_WRAP_LEN]; int8_t pg[DL_MAX], row[DL_MAX]; const char *lab[DL_MAX]; };
static DlMem *s_dm;
static int s_ndl, s_dpage, s_dpages = 1;

/* t at size s in lines of w px, at most max of them: broken between words (ui_wrap), else, for a
 * word longer than a line (an address run on), where the line is full. The lines used; 0 when it
 * needs more. Nothing is cut. */
static int wrapLines(const char *t, int s, int w, char lines[][UI_WRAP_LEN], int max)
{
    int n = ui_wrap(t, s, w, lines, max);
    if (n) return n;
    int per = (w + s) / (4 * s);                /* characters a line holds: shell_text_w(n, s) = 4sn - s */
    if (per < 1) per = 1;
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    int len = (int)strlen(t), need = (len + per - 1) / per;
    if (!len || need > max) return 0;
    for (int i = 0; i < need; ++i) {
        int k = len - i * per < per ? len - i * per : per;
        memcpy(lines[i], t + i * per, k);
        lines[i][k] = 0;
    }
    return need;
}

static void dline(const char *k, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void dline(const char *k, const char *fmt, ...)
{
    char v[96];                                 /* an FAA record whole: make, model and status */
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(v, sizeof v, fmt, ap);
    va_end(ap);
    if (!v[0] || !strcmp(v, "-")) return;
    upper(v);
    if (!s_dm) s_dm = (DlMem *)heap_caps_calloc(1, sizeof(DlMem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int room = DL_MAX - s_ndl, n = 1;
    if (!s_dm || room <= 0) return;
    char (*l)[UI_WRAP_LEN] = s_dm->l;
    const int w = LCD_W - UI_SAFE_X - DL_VX;
    if (shell_text_w(v, 2) <= w) strlcpy(l[0], v, UI_WRAP_LEN);   /* as it is, its double spaces kept */
    else n = wrapLines(v, 2, w, l, room);
    for (int i = 0; i < n; ++i) {
        DLine &e = s_dm->dl[s_ndl++];
        e.label = i ? "" : k;
        strlcpy(e.text, l[i], sizeof e.text);
        e.n = i ? 0 : n;
    }
}

/* The page of lines on screen: a value's lines kept on one page when they fit on one; a page
 * that starts under a label's run of lines (HEARD BY's nodes) gives it its label again. */
static void dlDraw(ui_canvas_t *c)
{
    if (!s_dm) return;                          /* no lines made */
    const DLine *dl = s_dm->dl;
    int8_t *pg = s_dm->pg, *row = s_dm->row;
    const char **lab = s_dm->lab;
    int page = 0, r = 0;
    const char *last = "";
    for (int i = 0; i < s_ndl; ++i) {
        if (dl[i].n && r && r + dl[i].n > DL_N) { page++; r = 0; }
        if (r == DL_N) { page++; r = 0; }
        pg[i] = page;
        lab[i] = dl[i].label[0] || r ? dl[i].label : last;
        if (dl[i].label[0]) last = dl[i].label;
        row[i] = r++;
    }
    s_dpages = page + 1;
    if (s_dpage >= s_dpages) s_dpage = s_dpages - 1;
    for (int i = 0; i < s_ndl; ++i) {
        if (pg[i] != s_dpage) continue;
        int y = DL_Y0 + row[i] * DL_DY;
        if (lab[i][0]) uc_text(c, UI_SAFE_X, y, lab[i], 2, C_DIM);
        uc_text(c, DL_VX, y, dl[i].text, 2, C_WHITE);
    }
}

static void drawDetail(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || s_detail < 0 || s_detail >= s_n) return;
    const Item &it = s_items[s_detail];
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    header(c, "", false);
    const char *tag;
    uint16_t kc;
    kindOf(it, &tag, &kc);
    int hx = UI_SAFE_X + shell_text_w("LIVE", 2) + 10;
    uc_text(c, hx, 4, tag, 2, kc);
    const char *mac = it.kind == K_DET ? it.u.det.mac : it.kind == K_DRONE ? it.u.dr.mac : it.kind == K_DEV ? it.u.dev.addr : "";
    strlcpy(s_aliasMac, mac, sizeof s_aliasMac);
    /* the header: tap the left half for back, NAME IT on the right */
    uc_text(c, hx + shell_text_w(tag, 2) + 10, 4, "< BACK", 2, C_CYAN);
    if (s_aliasMac[0]) uc_text_r(c, LCD_W - UI_SAFE_X, 4, "NAME IT", 2, C_CYAN);
    s_ndl = 0;
    char t[12], self[7];
    age(t, sizeof t, it.ms);
    rbmesh_self_id(self);
    switch (it.kind) {
    case K_DET: {
        const DashDet &d = it.u.det;
        dline("WHAT", "%s", d.desc[0] ? d.desc : dash_type_code(d.type));
        dline("ADDRESS", "%s", d.mac);
        dline("NAME", "%s", dash_alias(d.mac));
        dline("RADIO", "%s", d.wifi ? "WI-FI" : "BLUETOOTH");
        dline("RSSI", "%d DBM", d.rssi);
        dline("HEARD BY", "%s", strcmp(d.node, self) ? dash_node_name(d.node) : "THIS NODE");
        dline("SEEN", "%s AGO%s", t, d.isNew ? "  NEW" : "");
        const DashDev *dv = dash_dev(d.mac);
        if (dv) {
            char f[12];
            age(f, sizeof f, dv->first);
            dline("HITS", "%lu, FIRST %s AGO", (unsigned long)dv->hits, f);
            dline("MATCHED", "%s", dv->match);
            for (int k = 0; k < dv->nseen && k < 3; ++k)
                dline(k ? "" : "HEARD BY", "%s %d DBM", dash_node_name(dv->seen[k].node), dv->seen[k].rssi);
        }
        break;
    }
    case K_DRONE: {
        const DashDrone &d = it.u.dr;
        dline("ID", "%s", d.id);
        dline("NAME", "%s", dash_alias(d.mac));
        const FaaRec *f = faa_get(d.id);
        if (f && f->state == FAA_FOUND) dline("FAA", "%s %s %s", f->make, f->model, f->status);
        else if (f) dline("FAA", "%s", f->state == FAA_MISSING ? "NOT LISTED" : f->state == FAA_WAIT ? (map_wifi_ssid()[0] ? "LOOKING UP" : "NEEDS WI-FI") : "LOOKUP FAILED");
        dline("OPERATOR", "%s", d.op);
        dline("ADDRESS", "%s", d.mac);
        if (d.has & DASH_H_LOC) {
            dline("POSITION", "%.5f %.5f", d.lat, d.lon);
            dline("ALTITUDE", "%.0f M  %.0f AGL", d.alt, d.hagl);
            dline("SPEED", "%.1f M/S  HDG %.0f", d.spd, d.hdg);
        }
        if (d.has & DASH_H_SYS) dline("PILOT", "%.5f %.5f", d.plat, d.plon);
        dline("RSSI", "%d DBM", d.rssi);
        dline("HEARD BY", "%s", strcmp(d.node, self) ? dash_node_name(d.node) : "THIS NODE");
        dline("REPORTS", "%lu, LAST %s AGO", (unsigned long)d.reports, t);
        break;
    }
    case K_FPV: {
        const FpvEvent &e = it.u.fpv;
        dline("CHANNEL", "%s", e.ch);
        dline("FREQUENCY", "%u MHZ", e.mhz);
        dline("VIDEO", "%s", e.lock ? "FOUND" : "LOST");
        dline("LEVEL", "%u%%", e.level);
        dline("WHEN", "%s AGO", t);
        break;
    }
    case K_WD:
    case K_PKT: {
        const RbLiveRow &e = it.u.row;
        dline("TYPE", "%s", e.type);
        dline("SOURCE", "%s", e.src);
        dline("TO", "%s", e.dst);
        dline("BSSID", "%s", e.bssid);
        dline("NAME", "%s", e.name);
        if (e.ch) dline("CHANNEL", "%u", e.ch);
        dline("RSSI", "%d DBM", e.rssi);
        if (e.len) dline("LENGTH", "%u B", e.len);
        dline("SEEN", "%s AGO%s", t, it.kind == K_WD && (e.flags & RBL_F_NEW) ? "  FIRST TIME" : "");
        break;
    }
    case K_DEV: {
        const Dev &e = it.u.dev;
        char f[12];
        age(f, sizeof f, e.first);
        dline("ADDRESS", "%s", e.addr);
        dline("ALIAS", "%s", dash_alias(e.addr));
        dline("NAME", "%s", e.name);
        dline("TYPE", "%s", e.type);
        if (e.ch) dline("CHANNEL", "%u", e.ch);
        dline("RSSI", "%d DBM", e.rssi);
        dline("HEARD", "%u TIMES", e.seen);
        dline("FIRST/LAST", "%s / %s AGO", f, t);   /* clear of its value */
        if (e.node[0]) dline("HEARD BY", "%s", dash_node_name(e.node));   /* its row's node, when the row had no room */
        dline("VIA", "%s", e.via == V_WD ? "WARDRIVE" : e.via == V_PKT ? "PCAP / BLE SNIFF" : "CAPTURE");
        break;
    }
    default: {
        const RbCapRow &e = it.u.cap;
        dline("TYPE", "%s", e.t);
        dline("SOURCE", "%s", e.addr);
        dline("NAME", "%s", e.name);
        dline("CHANNEL", "%u", e.ch);
        dline("RSSI", "%d DBM", e.rssi);
        dline("LENGTH", "%u B", e.len);
        dline("SEEN", "%s AGO", t);
        break;
    }
    }
    dlDraw(c);
    if (s_dpages > 1) ui_bar_dots(s_dpages, s_dpage);
    ui_push_all();
}

static void draw(void)
{
    if (s_detail >= 0) drawDetail();
    else drawList();
    s_ver = live_ver();
}

/* ------------------------------------------------------------- the app */
static void setTop(int t)
{
    int rows = rowsAt().rows;
    if (t > s_n - rows) t = s_n - rows;
    if (t < 0) t = 0;
    bool was = s_top;
    s_top = t;
    if (!t && was && s_sort == S_NEW) collect(true);   /* back at the top: stream again */
}

static void live_enter(void)
{
    s_top = 0;
    s_detail = -1;
    s_dragging = false;
    shell_drag_area(0, LIST_Y, LCD_W, LIST_ROOM);
    collect(true);
    s_drawMs = millis();
    draw();
}

static void set_filter(int f)
{
    s_filter = (f + F_N) % F_N;
    s_top = 0;
    s_detail = -1;
    shell_beep(1200, 15);
    collect(true);
    draw();
}

static void set_sort(int f)
{
    s_sort = (f + S_N) % S_N;
    s_top = 0;
    shell_beep(1200, 15);
    collect(true);
    draw();
}

static void close_detail(void)
{
    s_detail = -1;
    s_dpage = 0;
    if (!s_top && s_sort == S_NEW) collect(true);
    draw();
}

/* The detail's next (dir 1) or previous page; wrap: past the last, the first again. */
static bool detailPage(int dir, bool wrap)
{
    if (s_dpages < 2) return false;
    int p = s_dpage + dir;
    if (wrap) p = (p + s_dpages) % s_dpages;
    if (p < 0 || p >= s_dpages) return false;
    s_dpage = p;
    shell_beep(1200, 15);
    draw();
    return true;
}

static void alias_done(const char *text, bool ok)
{
    if (ok) {
        char line[96];
        snprintf(line, sizeof line, "alias %s %s", s_aliasMac, text[0] ? text : "-");
        rbmesh_console_line(line);                    /* the same path as the phone's: ALIAS goes out */
        shell_toast(text[0] ? "NAMED" : "NAME CLEARED", C_CYAN, 1200);
    }
    draw();
}

static bool live_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (s_detail >= 0) {
        if (ev == TOUCH_TAP && y < LIST_Y && x > LCD_W / 2 && s_aliasMac[0]) {
            ui_kb_open("NAME THIS DEVICE (EMPTY CLEARS)", dash_alias(s_aliasMac), 32, alias_done);
            return true;
        }
        if (ev == TOUCH_TAP && y < LIST_Y) close_detail();
        else if (ev == TOUCH_SWIPE_RIGHT) {
            if (!detailPage(-1, false)) close_detail();   /* back a page, from the first to the list */
        } else if (ev == TOUCH_SWIPE_LEFT) detailPage(1, false);
        else if (ev == TOUCH_TAP && y < UI_BODY_H) detailPage(1, true);
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT) { set_filter(s_filter + 1); return true; }
    if (ev == TOUCH_SWIPE_RIGHT) { set_filter(s_filter - 1); return true; }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    if (y < LIST_Y) {
        if (x < LCD_W / 2) set_filter(s_filter + 1);
        else set_sort(s_sort + 1);
        return true;
    }
    const uz_rows_t m = rowsAt();
    int k = (y - LIST_Y) / m.row_h, i = s_top + k;
    if (k < m.rows && i >= 0 && i < s_n) {          /* a whole row on screen; the bar's rows, none */
        s_detail = i;
        s_dpage = 0;
        shell_beep(1600, 15);
        draw();
    }
    return true;
}

// Single-finger contact in the list only. Never resume after scrolling or a pinch.
static bool live_list_open() { return s_detail < 0; }
static bool zoomTick()
{
    static uint32_t contact, next;
    static bool tracking, blocked, stepped;
    int x0, y0, x, y, x2, y2;
    uint32_t gen;
    bool multi;
    if (s_detail >= 0 || !shell_drag(&x0, &y0, &x, &y)) {
        tracking = false;
        return false;
    }
    if (shell_fingers(&x, &y, &x2, &y2, &gen, &multi) != 1 || multi) {
        tracking = s_dragging = false;
        return true;
    }
    const uint32_t now = millis();
    if (!tracking || contact != gen) {
        tracking = true;
        contact = gen;
        blocked = stepped = false;
        next = now + 1000;
    }
    if (abs(x - x0) > 10 || abs(y - y0) > 10) blocked = true;
    if (!blocked && (int32_t)(now - next) >= 0) {
        next += 1000;
        stepped = true;
        s_dragging = false;
        s_level = (s_level + 1) % 5;
        setTop(s_top);
        draw();
        char label[24];
        snprintf(label, sizeof label, "ZOOM %d/5   %d ROWS", s_level + 1, rowsAt().rows);
        shell_toast(label, C_CYAN, 500);
        s_drawMs = now;
    }
    return stepped;
}

static void live_tick(void)
{
    if (ui_kb_active()) return;
    if (zoomTick()) return;
    uint32_t now = millis();
    int x0, y0, x, y;
    if (shell_drag(&x0, &y0, &x, &y)) {
        if (!s_dragging) { s_dragging = true; s_dragTop = s_top; }
        s_dx0 = x0, s_dy0 = y0, s_dx = x, s_dy = y;
        if (s_detail >= 0) return;
        if (abs(x - x0) > 2 * abs(y - y0) && abs(x - x0) > 20) return;
        if (now - s_dragMs >= 40) {
            s_dragMs = now;
            int t = s_dragTop + (y0 - y) / rowsAt().row_h;
            if (t != s_top) {
                setTop(t);
                draw();
            }
        }
        return;
    }
    if (s_dragging) {
        s_dragging = false;
        int dx = s_dx - s_dx0, dy = s_dy - s_dy0;
        if (abs(dx) >= 60 && abs(dy) < 40) {
            live_touch(dx > 0 ? TOUCH_SWIPE_RIGHT : TOUCH_SWIPE_LEFT, s_dx, s_dy);
            return;
        }
    }
    if (now - s_drawMs < 250) return;
    if (live_ver() != s_ver || now - s_drawMs > 1000) {
        s_drawMs = now;
        collect(false);
        draw();
    }
}

static bool live_button(int btn, bool long_press)
{
    if (long_press || ui_kb_active()) return true;
    if (s_detail >= 0) {
        if (btn != 1 || !detailPage(1, true)) close_detail();   /* USR2 turns a long one's pages */
        return true;
    }
    int rows = rowsAt().rows;
    if (btn == 1) setTop(s_top + rows < s_n ? s_top + rows : 0);
    else {
        setTop(0);
        collect(true);
    }
    draw();
    return true;
}

static void live_exit(void)
{
    ui_kb_abort();
    shell_drag_area(0, 0, 0, 0);
}

/* Back one level: a detail (any of its pages) to the list, LIVE's top. */
static bool live_back(void)
{
    if (s_detail < 0) return false;
    close_detail();
    return true;
}

const App k_app_live = { "LIVE", live_enter, live_exit, live_tick, live_touch, live_button, false, false, live_list_open, live_back };
