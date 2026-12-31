/**
 * rb_dash.cpp - see rb_dash.h.
 */
#include "rb_dash.h"

#include <Preferences.h>
#include <esp_heap_caps.h>
#include <math.h>

#include "det_kind.h"
#include "mesh.h"
#include "rb_hooks.h"
#include "rb_mesh.h"
#include "rb_pace.h"
#include "rid.h"
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

static_assert(DK_FT_CID == RB_FT_CID && DK_FT_SVC == RB_FT_SVC && DK_FT_UUID128 == RB_FT_UUID128 && DK_FT_MFR == RB_FT_MFRDATA,
              "det_kind.h reads the mesh's filter types");

#define DASH_NVS "recon-dash"

struct DashAlias { char mac[18]; char alias[24]; };

struct DashState {
    uint32_t version;
    int nnodes;
    DashNode nodes[DASH_NODES];
    DashNode *sorted[DASH_NODES];
    bool sortDirty;
    int ndets, detHead;
    DashDet dets[DASH_DETS];
    int ndevs;
    DashDev devs[DASH_DEVS];
    DashDev *devOrder[DASH_DEVS];
    int ndrones;
    DashDrone drones[DASH_DRONES];
    DashDrone *droneOrder[DASH_DRONES];
    uint16_t hourly[24];
    uint32_t hourBase;        /* uptime hour of hourly[23] */
    int nmuted;
    char muted[DASH_MUTED][18];
    int naliases;
    DashAlias aliases[DASH_ALIASES];
    char prox[18];
    int proxRssi;
    uint32_t proxMs, proxBeepAt;
};

static DashState *S;

/* The card log (recon_shell sd_log.cpp; weak, absent in other images): every detection
 * and every node position that comes through here. */
void sdlog_det(const char *node, const char *mac, const char *match, const char *desc, int rssi, uint8_t type, bool wifi,
               bool update) __attribute__((weak));
void sdlog_pos(const char *id, double lat, double lon, float acc, uint8_t sats) __attribute__((weak));

static void bump(void) { S->version++; }

static void macNorm(char out[18], const char *in)
{
    strlcpy(out, in ? in : "", 18);
    for (char *p = out; *p; ++p) *p = (char)toupper((unsigned char)*p);
}

/* ------------------------------------------------------------- storage */
static void saveMuted(void)
{
    Preferences p;
    if (!p.begin(DASH_NVS, false)) return;
    p.putBytes("mute", S->muted, S->nmuted * 18);
    p.end();
}

static void saveAliases(void)
{
    Preferences p;
    if (!p.begin(DASH_NVS, false)) return;
    p.putBytes("alias", S->aliases, S->naliases * sizeof(DashAlias));
    p.end();
}

void dash_begin(void)
{
    if (!S) {
        S = (DashState *)heap_caps_calloc(1, sizeof(DashState), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!S) S = (DashState *)calloc(1, sizeof(DashState));   /* no PSRAM: the heap */
        if (!S) return;
    }
    Preferences p;
    if (p.begin(DASH_NVS, true)) {
        size_t n = p.getBytesLength("mute");
        if (n && n % 18 == 0 && n <= sizeof(S->muted)) {
            p.getBytes("mute", S->muted, n);
            S->nmuted = (int)(n / 18);
        }
        n = p.getBytesLength("alias");
        if (n && n % sizeof(DashAlias) == 0 && n <= sizeof(S->aliases)) {
            p.getBytes("alias", S->aliases, n);
            S->naliases = (int)(n / sizeof(DashAlias));
        }
        p.end();
    }
    S->hourBase = millis() / 3600000UL;
    S->sortDirty = true;
    bump();
}

bool dash_muted(const char *mac)
{
    if (!S) return false;
    char m[18];
    macNorm(m, mac);
    for (int i = 0; i < S->nmuted; ++i)
        if (!strcmp(S->muted[i], m)) return true;
    return false;
}

void dash_mute_toggle(const char *mac)
{
    if (!S) return;
    char m[18];
    macNorm(m, mac);
    for (int i = 0; i < S->nmuted; ++i)
        if (!strcmp(S->muted[i], m)) {
            memmove(S->muted[i], S->muted[i + 1], (S->nmuted - i - 1) * 18);
            S->nmuted--;
            saveMuted();
            bump();
            return;
        }
    if (S->nmuted == DASH_MUTED) {   /* full: forget the oldest */
        memmove(S->muted[0], S->muted[1], (DASH_MUTED - 1) * 18);
        S->nmuted--;
    }
    strlcpy(S->muted[S->nmuted++], m, 18);
    saveMuted();
    bump();
}

const char *dash_alias(const char *mac)
{
    if (!S) return "";
    char m[18];
    macNorm(m, mac);
    for (int i = 0; i < S->naliases; ++i)
        if (!strcmp(S->aliases[i].mac, m)) return S->aliases[i].alias;
    return "";
}

bool dash_set_alias(const char *mac, const char *alias)
{
    if (!S) return false;
    char m[18];
    macNorm(m, mac);
    int at = -1;
    for (int i = 0; i < S->naliases; ++i)
        if (!strcmp(S->aliases[i].mac, m)) at = i;
    if (!alias || !alias[0]) {
        if (at < 0) return true;
        memmove(&S->aliases[at], &S->aliases[at + 1], (S->naliases - at - 1) * sizeof(DashAlias));
        S->naliases--;
    } else {
        if (at < 0) {
            if (S->naliases == DASH_ALIASES) return false;
            at = S->naliases++;
            strlcpy(S->aliases[at].mac, m, 18);
        }
        strlcpy(S->aliases[at].alias, alias, sizeof(S->aliases[at].alias));
    }
    saveAliases();
    bump();
    /* the phone app keeps the same names: tell it (USB and Bluetooth) */
    char n[64];
    rb_json_esc(n, sizeof n, alias ? alias : "");
    Serial.printf("ALIAS {\"mac\":\"%s\",\"name\":\"%s\"}\n", m, n);
    return true;
}

/* alias list: every name kept here (NVS, DASH_ALIASES at most), to the link that asked,
 * paced (rb_pace.h); an ALIAS line goes out only when one changes. */
void dash_alias_list(void)
{
    rb_list_begin("alias list");
    for (int i = 0; S && i < S->naliases; ++i) {
        char n[64];
        rb_json_esc(n, sizeof n, S->aliases[i].alias);
        rb_list_printf("ALIASL {\"mac\":\"%s\",\"name\":\"%s\"}\n", S->aliases[i].mac, n);
    }
    rb_list_end();
}

/* --------------------------------------------------------------- nodes */
static DashNode *nodeGet(const char *id, bool create)
{
    if (!id || strlen(id) != 6) return nullptr;
    for (int i = 0; i < S->nnodes; ++i)
        if (!strcasecmp(S->nodes[i].id, id)) return &S->nodes[i];
    if (!create) return nullptr;
    DashNode *n;
    if (S->nnodes < DASH_NODES) {
        n = &S->nodes[S->nnodes++];
    } else {                         /* full: reuse the longest silent one, never ourselves */
        n = nullptr;
        for (int i = 0; i < S->nnodes; ++i)
            if (!S->nodes[i].self && (!n || S->nodes[i].heardMs < n->heardMs)) n = &S->nodes[i];
        if (!n) return nullptr;
    }
    memset(n, 0, sizeof(*n));
    strlcpy(n->id, id, sizeof(n->id));
    for (char *p = n->id; *p; ++p) *p = (char)toupper((unsigned char)*p);
    n->buzzer = n->led = 2;
    char self[7];
    rbmesh_self_id(self);
    n->self = !strcmp(self, n->id);
    S->sortDirty = true;
    return n;
}

static void sortNodes(void)
{
    if (!S->sortDirty) return;
    S->sortDirty = false;
    for (int i = 0; i < S->nnodes; ++i) S->sorted[i] = &S->nodes[i];
    auto rank = [](const DashNode *n) { return n->self ? 0 : n->home ? 1 : 2; };
    for (int i = 1; i < S->nnodes; ++i)
        for (int j = i; j > 0; --j) {
            DashNode *a = S->sorted[j - 1], *b = S->sorted[j];
            int ra = rank(a), rb = rank(b);
            if (ra < rb || (ra == rb && strcmp(a->id, b->id) <= 0)) break;
            S->sorted[j - 1] = b;
            S->sorted[j] = a;
        }
}

int dash_nodes(DashNode **out)
{
    if (!S) return 0;
    sortNodes();
    for (int i = 0; i < S->nnodes; ++i) out[i] = S->sorted[i];
    return S->nnodes;
}

const DashNode *dash_node(const char *id) { return S ? nodeGet(id, false) : nullptr; }

const char *dash_node_name(const char *id)
{
    const DashNode *n = dash_node(id);
    return n && n->alias[0] ? n->alias : id;
}

bool dash_node_up(const DashNode &n)
{
    return n.self || (n.heardMs && millis() - n.heardMs < DASH_NODE_UP_MS);
}

const char *dash_node_kind(const DashNode &n)
{
#ifdef BOARD_OUISPY_XIAO
    if (n.self) return "OUI SPY";
#else
    if (n.self) return "RECON";
#endif
    size_t l = strlen(n.fw);
    if (!l) return n.hasStatus ? "DETECTOR" : "NODE";
    switch (n.fw[l - 1]) {
        case 'S': return "SKY SPY";
        case 'W': return "WARDRIVE";
        case 'G': return "GPS";
        case 'Y': return "GPS WARDRIVE";
        case 'R': return "RECON";
        case 'U': return "OUI SPY";   /* an OUI-SPY board running the Recon's firmware */
        case 'M': return "MESH DETECT";   /* an OUI SPY with a Meshtastic link (meshbridge/) */
        case 'N': return "SENSOR";    /* a mesh sensor node (sensor-node/: the mmWave radar kit) */
        default:  return "DETECTOR";
    }
}

/* The same idea as the dashboard's per-node hue: a stable colour from the id. */
uint16_t dash_node_color(const char *id)
{
    uint32_t h = 2166136261u;
    for (const char *p = id; p && *p; ++p) h = (h ^ (uint8_t)toupper((unsigned char)*p)) * 16777619u;
    float hue = (float)(h % 360), s = 0.85f, l = 0.58f;
    float c = (1 - fabsf(2 * l - 1)) * s, x = c * (1 - fabsf(fmodf(hue / 60.0f, 2) - 1)), m = l - c / 2;
    float r, g, b;
    if (hue < 60) { r = c; g = x; b = 0; }
    else if (hue < 120) { r = x; g = c; b = 0; }
    else if (hue < 180) { r = 0; g = c; b = x; }
    else if (hue < 240) { r = 0; g = x; b = c; }
    else if (hue < 300) { r = x; g = 0; b = c; }
    else { r = c; g = 0; b = x; }
    return rgb565_swapped((uint8_t)((r + m) * 255), (uint8_t)((g + m) * 255), (uint8_t)((b + m) * 255));
}

static void heard(const char *id)
{
    DashNode *n = nodeGet(id, true);
    if (n) n->heardMs = millis();
}

void dash_status(const char *id, const uint8_t *d, uint8_t len)
{
    if (!S || len < STATUS_LEN_BASE || d[0] != STATUS_FMT) return;
    DashNode *n = nodeGet(id, true);
    if (!n) return;
    auto get32 = [&](int at) { uint32_t v; memcpy(&v, d + at, 4); return v; };
    n->hasStatus = true;
    n->statusMs = n->heardMs = millis();
    if (n->home != (d[1] == 1)) S->sortDirty = true;
    n->home = d[1] == 1;
    n->ch = d[3];
    n->buzzer = d[4] & 1;
    n->led = (d[4] >> 1) & 1;
    n->keyed = (d[4] >> 2) & 1;
    n->peers = d[5];
    n->lrssi = (int8_t)d[6];
    n->up = get32(14);
    n->heap = get32(18);
    memcpy(n->fw, d + 36, 16);
    n->fw[16] = 0;
    for (char *p = n->fw; *p; ++p) if (*p < 0x20 || *p > 0x7e) *p = ' ';
    while (strlen(n->fw) && n->fw[strlen(n->fw) - 1] == ' ') n->fw[strlen(n->fw) - 1] = 0;
    if (len >= STATUS_LEN) n->kfp = (uint32_t)d[52] << 24 | d[53] << 16 | d[54] << 8 | d[55];
    if (len > STATUS_LEN && d[STATUS_LEN] <= 8) {
        uint16_t at = STATUS_LEN + 1 + d[STATUS_LEN] * 5;
        if (at < len && d[at] <= 32 && at + 1 + d[at] <= len) {
            memcpy(n->alias, d + at + 1, d[at]);
            n->alias[d[at]] = 0;
        }
    }
    bump();
}

void dash_pos(const char *id, double lat, double lon, float acc, uint8_t sats)
{
    if (sdlog_pos) sdlog_pos(id, lat, lon, acc, sats);
    if (!S) return;
    DashNode *n = nodeGet(id, true);
    if (!n) return;
    n->hasPos = true;
    n->lat = lat;
    n->lon = lon;
    n->acc = acc;
    n->sats = sats;
    n->posMs = n->heardMs = millis();
    bump();
}

/* ---------------------------------------------------------- detections */
static void hourRoll(void)
{
    uint32_t h = millis() / 3600000UL;
    if (h == S->hourBase) return;
    uint32_t shift = h - S->hourBase;
    if (shift >= 24) memset(S->hourly, 0, sizeof(S->hourly));
    else {
        memmove(S->hourly, S->hourly + shift, (24 - shift) * sizeof(uint16_t));
        memset(S->hourly + 24 - shift, 0, shift * sizeof(uint16_t));
    }
    S->hourBase = h;
}

static DashDev *devGet(const char *mac, bool create)
{
    for (int i = 0; i < S->ndevs; ++i)
        if (!strcmp(S->devs[i].mac, mac)) return &S->devs[i];
    if (!create) return nullptr;
    DashDev *d;
    if (S->ndevs < DASH_DEVS) d = &S->devs[S->ndevs++];
    else {
        d = &S->devs[0];
        for (int i = 1; i < S->ndevs; ++i)
            if (S->devs[i].last < d->last) d = &S->devs[i];
    }
    memset(d, 0, sizeof(*d));
    strlcpy(d->mac, mac, sizeof(d->mac));
    d->first = millis();
    return d;
}

static void devSeen(DashDev *d, const char *node, int rssi)
{
    uint32_t now = millis();
    int at = -1;
    for (int i = 0; i < d->nseen; ++i)
        if (!strcmp(d->seen[i].node, node)) at = i;
    if (at < 0) {
        if (d->nseen < DASH_SEEN) at = d->nseen++;
        else {   /* replace the weakest or stalest */
            at = 0;
            for (int i = 1; i < d->nseen; ++i)
                if (d->seen[i].ms < d->seen[at].ms || (d->seen[i].ms == d->seen[at].ms && d->seen[i].rssi < d->seen[at].rssi)) at = i;
        }
        strlcpy(d->seen[at].node, node, 7);
    }
    d->seen[at].rssi = (int8_t)rssi;
    d->seen[at].ms = now;
    for (int i = 1; i < d->nseen; ++i)
        for (int j = i; j > 0 && d->seen[j].rssi > d->seen[j - 1].rssi; --j) {
            DashSeen t = d->seen[j];
            d->seen[j] = d->seen[j - 1];
            d->seen[j - 1] = t;
        }
}

void dash_det(const char *node, const char *mac, const char *match, const char *desc, int rssi,
              uint8_t type, bool wifi, bool update)
{
    if (sdlog_det) sdlog_det(node, mac, match, desc, rssi, type, wifi, update);
    if (!S) return;
    char m[18];
    macNorm(m, mac);
    /* The mesh appends "[mesh XXXXXX]" to a relayed desc: the node is shown on its own. */
    char ds[40];
    strlcpy(ds, desc ? desc : "", sizeof(ds));
    char *tag = strstr(ds, "[mesh ");
    if (tag) {
        *tag = 0;
        for (int k = (int)strlen(ds) - 1; k >= 0 && ds[k] == ' '; --k) ds[k] = 0;
    }
    heard(node);
    DashNode *n = nodeGet(node, false);
    uint32_t now = millis();

    DashDev *d = devGet(m, true);
    if (ds[0]) strlcpy(d->desc, ds, sizeof(d->desc));
    if (match && match[0]) strlcpy(d->match, match, sizeof(d->match));
    d->type = type;
    d->wifi = wifi;
    d->last = now;
    d->hits++;
    devSeen(d, node, rssi);
    d->lastRssi = (int8_t)rssi;
    d->kind = det_kind(m, d->match, type, d->desc);   /* (an update may carry no match: the kept one)*/
    if (!strcasecmp(S->prox, m)) { S->proxRssi = rssi; S->proxMs = now; }

    if (!update) {
        if (n) n->dets++;
        hourRoll();
        if (S->hourly[23] < 65535) S->hourly[23]++;
        S->detHead = (S->detHead + 1) % DASH_DETS;
        if (S->ndets < DASH_DETS) S->ndets++;
        DashDet &e = S->dets[S->detHead];
        e.ms = now;
        strlcpy(e.node, node, sizeof(e.node));
        strlcpy(e.mac, m, sizeof(e.mac));
        strlcpy(e.desc, ds, sizeof(e.desc));
        e.type = type;
        e.wifi = wifi;
        e.isNew = true;
        e.rssi = (int8_t)rssi;
        e.kind = d->kind;
    }
    bump();
}

void dash_raw(const char *mac, int rssi)
{
    if (!S || !S->prox[0] || strcasecmp(S->prox, mac)) return;
    S->proxRssi = rssi;
    S->proxMs = millis();
    bump();
}

int dash_det_count(void) { return S ? S->ndets : 0; }

/* dash list: the DASH screen's ring of the newest catches, newest first, each with the ms
 * since it was caught, to the link that asked, paced (rb_pace.h). */
void dash_det_list(void)
{
    rb_list_begin("dash list");
    uint32_t now = millis();
    for (int i = 0; i < dash_det_count(); ++i) {
        const DashDet *d = dash_det_at(i);
        char ds[96];
        rb_json_esc(ds, sizeof ds, d->desc);
        const char *kind = (d->kind & DK_AXON) ? "axon" : (d->kind & DK_FLOCK) ? "flock" : (d->kind & DK_TRACKER) ? "tracker"
                         : (d->kind & DK_MESHT) ? "meshtastic" : (d->kind & DK_FOX) ? "fox" : "";
        rb_list_printf("DASHDET {\"mac\":\"%s\",\"node\":\"%s\",\"type\":\"%s\",\"desc\":\"%s\",\"rssi\":%d,"
                       "\"dom\":\"%s\",\"kind\":\"%s\",\"muted\":%d,\"age\":%lu}\n",
                       d->mac, d->node, dash_type_code(d->type), ds, d->rssi, d->wifi ? "wifi" : "ble", kind,
                       dash_muted(d->mac) ? 1 : 0, (unsigned long)(now - d->ms));
    }
    rb_list_end();
}

const DashDet *dash_det_at(int i)
{
    if (!S || i < 0 || i >= S->ndets) return nullptr;
    return &S->dets[(S->detHead - i + DASH_DETS) % DASH_DETS];
}

int dash_devs(DashDev **out, bool liveOnly)
{
    if (!S) return 0;
    uint32_t now = millis();
    int n = 0;
    for (int i = 0; i < S->ndevs; ++i)
        if (!liveOnly || now - S->devs[i].last < DASH_LIVE_MS) out[n++] = &S->devs[i];
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0 && out[j]->last > out[j - 1]->last; --j) {
            DashDev *t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

const DashDev *dash_dev(const char *mac)
{
    if (!S) return nullptr;
    char m[18];
    macNorm(m, mac);
    return S ? devGet(m, false) : nullptr;
}

void dash_hourly(uint16_t out[24])
{
    if (!S) { memset(out, 0, 24 * sizeof(uint16_t)); return; }
    hourRoll();
    memcpy(out, S->hourly, sizeof(S->hourly));
}

uint32_t dash_dets_24h(void)
{
    if (!S) return 0;
    hourRoll();
    uint32_t t = 0;
    for (int i = 0; i < 24; ++i) t += S->hourly[i];
    return t;
}

/* The newest detection of a device that isn't muted (muting one later hides it here too). */
const DashDet *dash_last_alert(void)
{
    for (int i = 0; S && i < S->ndets; ++i) {
        const DashDet *e = dash_det_at(i);
        if (!dash_muted(e->mac)) return e;
    }
    return nullptr;
}

/* -------------------------------------------------------------- drones */
static int16_t rd16(const uint8_t *&p) { int16_t v = (int16_t)(p[0] | (p[1] << 8)); p += 2; return v; }
static int32_t rd32(const uint8_t *&p) { int32_t v = (int32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); p += 4; return v; }

static void strField(char *out, size_t n, const uint8_t *p, int max)
{
    int k = 0;
    for (int i = 0; i < max && p[i] && k < (int)n - 1; ++i)
        out[k++] = (p[i] >= 0x20 && p[i] < 0x7f) ? (char)p[i] : '?';
    out[k] = 0;
}

/* A drone's path grows in PSRAM only: internal RAM is the Bluetooth controller's (a path in it
 * once ran the controller out). No PSRAM to grow into: the path gets coarser, never shorter. */
static void *trkRealloc(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void trkFree(void *p) { heap_caps_free(p); }

/* Two entries found to be one drone (the same ID on two radios, dash_link.h): b's address and
 * its links go to o's links, and what o lacks from b (its position and path, its pilot, its
 * operator); b's slot is freed, the last entry moving into it. Returns where o is now. */
static DashDrone *fold(DashDrone *o, DashDrone *b)
{
    dash_link_add(&o->links, o->mac, b->mac, b->own);
    for (int i = 0; i < b->links.n; ++i) dash_link_add(&o->links, o->mac, b->links.mac[i], b->links.src[i]);
    /* the newest fix, and the longer path (both of the same drone's GPS) */
    bool bLoc = b->has & DASH_H_LOC, oLoc = o->has & DASH_H_LOC;
    if (bLoc && (!oLoc || (int32_t)(b->trk.lastFixMs - o->trk.lastFixMs) > 0)) {
        o->lat = b->lat; o->lon = b->lon; o->alt = b->alt; o->hagl = b->hagl;
        o->spd = b->spd; o->vspd = b->vspd; o->hdg = b->hdg; o->status = b->status;
    }
    if (b->trk.n > o->trk.n) {
        DashTrk t = o->trk;
        o->trk = b->trk;
        b->trk = t;          /* o's shorter path goes with b, and is freed with it */
    }
    if (!o->plat && !o->plon) { o->plat = b->plat; o->plon = b->plon; }
    if (!o->op[0]) strlcpy(o->op, b->op, sizeof(o->op));
    if (!o->desc[0]) strlcpy(o->desc, b->desc, sizeof(o->desc));
    if (!o->uaType) o->uaType = b->uaType;
    o->has |= b->has;
    o->reports += b->reports;
    if ((int32_t)(b->first - o->first) < 0) o->first = b->first;
    if ((int32_t)(b->last - o->last) > 0) o->last = b->last;
    dash_trk_free(&b->trk, trkFree);
    DashDrone *last = &S->drones[--S->ndrones];
    if (b != last) {
        *b = *last;          /* its path's memory moves with it */
        if (o == last) o = b;
        memset(&last->trk, 0, sizeof(last->trk));   /* b owns it now: the slot's next drone must not free it */
    }
    return o;
}

/* The rid.cpp wire body (RID_BODY_LEN), the same bytes the mesh carries, and its extension
 * (RID_EXT_LEN) when len has it: the time the drone took its fix. A drone sending the same ID
 * on another radio (another address) is the same drone: one entry, its other addresses linked. */
void dash_drone(const uint8_t *b, int len)
{
    if (!S) return;
    const uint8_t *p = b;
    char node[7];
    snprintf(node, sizeof(node), "%02X%02X%02X", p[0], p[1], p[2]);
    p += 3;
    int8_t rssi = (int8_t)*p++;
    uint8_t src = *p++, has = *p++;
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", p[0], p[1], p[2], p[3], p[4], p[5]);
    p += 6;
    double lat = rd32(p) / 1e7, lon = rd32(p) / 1e7;
    int altGeo = rd16(p);
    rd16(p);   /* baro */
    int height = rd16(p);
    float spd = (uint16_t)rd16(p) / 100.0f, vspd = rd16(p) / 100.0f, dir = (uint16_t)rd16(p) / 10.0f;
    uint8_t status = *p++, uaType = *p++, idType = *p++;
    p++;       /* operator location type */
    double plat = rd32(p) / 1e7, plon = rd32(p) / 1e7;
    rd16(p);   /* pilot altitude */

    uint32_t now = millis();
    char id[21] = "";
    if (has & DASH_H_BASIC) strField(id, sizeof(id), p, 20);
    DashDrone *d = nullptr;
    for (int i = 0; i < S->ndrones && !d; ++i)
        if (!strcmp(S->drones[i].mac, mac) || dash_link_idx(&S->drones[i].links, mac) >= 0) d = &S->drones[i];
    /* The same aircraft already known under another address (its other radio): one drone, kept
     * under the address heard first. */
    if (id[0]) {
        for (int i = 0; i < S->ndrones; ++i) {
            DashDrone *o = &S->drones[i];
            if (o == d || !rid_same_aircraft(o->id, o->idType, id, idType)) continue;
            if (!d) d = o;
            else if ((int32_t)(o->first - d->first) <= 0) d = fold(o, d);
            else d = fold(d, o);
            break;
        }
        if (d) dash_link_add(&d->links, d->mac, mac, src);
    }
    if (!d) {
        if (S->ndrones < DASH_DRONES) d = &S->drones[S->ndrones++];
        else {
            d = &S->drones[0];
            for (int i = 1; i < S->ndrones; ++i)
                if (S->drones[i].last < d->last) d = &S->drones[i];
        }
        dash_trk_free(&d->trk, trkFree);   /* the slot's last drone and its path */
        memset(d, 0, sizeof(*d));
        strlcpy(d->mac, mac, sizeof(d->mac));
        d->first = now;
    }
    /* Keep the strongest hearer while it stays fresh. */
    if (!d->node[0] || !strcmp(d->node, node) || rssi > d->rssi || now - d->last > 10000) {
        strlcpy(d->node, node, sizeof(d->node));
        d->rssi = rssi;
    }
    heard(node);
    d->src = src;
    if (!strcmp(d->mac, mac)) d->own = src;
    d->has |= has;
    d->last = now;
    d->reports++;
    if (has & DASH_H_BASIC) { strlcpy(d->id, id, sizeof(d->id)); d->uaType = uaType; d->idType = idType; }
    /* A fix older than the newest one taken (another node's late report of it): it says who
     * heard the drone, and moves neither the drone, its path nor its pilot. */
    uint16_t fixDs = 0xFFFF;
    if (len >= RID_BODY_LEN + 6 && b[RID_BODY_LEN] == 1)
        fixDs = (uint16_t)(b[RID_BODY_LEN + 4] | (b[RID_BODY_LEN + 5] << 8));
    bool fix = (has & DASH_H_LOC) && (lat != 0 || lon != 0);
    bool late = fix && dash_trk_late(&d->trk, fixDs);
    if (fix && !late) {
        d->lat = lat; d->lon = lon;
        d->alt = (float)altGeo; d->hagl = (float)height;
        d->spd = spd; d->vspd = vspd; d->hdg = dir;
        d->status = status;
        dash_trk_add(&d->trk, lat, lon, now, trkRealloc);
    }
    if (!late && has & DASH_H_SYS && (plat != 0 || plon != 0)) { d->plat = plat; d->plon = plon; }
    if (has & DASH_H_OP) strField(d->op, sizeof(d->op), p + 20, 20);
    if (has & DASH_H_SELF) strField(d->desc, sizeof(d->desc), p + 40, 23);
    bump();
}

/* A drone that is none: a DroneScout bridge's own Remote ID (rid.cpp), its name heard after its
 * first report made a drone of it. Its entry and its path go, the last entry moving into its slot. */
void dash_drone_forget(const char *mac)
{
    for (int i = 0; S && i < S->ndrones; ++i) {
        DashDrone *d = &S->drones[i];
        if (strcasecmp(d->mac, mac)) continue;
        dash_trk_free(&d->trk, trkFree);
        DashDrone *last = &S->drones[--S->ndrones];
        if (d != last) {
            *d = *last;      /* its path's memory moves with it */
            memset(&last->trk, 0, sizeof(last->trk));
        }
        bump();
        return;
    }
}

int dash_drones(DashDrone **out)
{
    if (!S) return 0;
    int n = S->ndrones;
    for (int i = 0; i < n; ++i) out[i] = &S->drones[i];
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0 && out[j]->last > out[j - 1]->last; --j) {
            DashDrone *t = out[j];
            out[j] = out[j - 1];
            out[j - 1] = t;
        }
    return n;
}

const DashDrone *dash_drone_by(const char *mac)
{
    for (int i = 0; S && i < S->ndrones; ++i)
        if (!strcasecmp(S->drones[i].mac, mac) || dash_link_idx(&S->drones[i].links, mac) >= 0) return &S->drones[i];
    return nullptr;
}

int dash_drones_live(void)
{
    int n = 0;
    uint32_t now = millis();
    for (int i = 0; S && i < S->ndrones; ++i)
        if (now - S->drones[i].last < DASH_LIVE_MS) n++;
    return n;
}

/* ------------------------------------------------------------ proximity */
void dash_set_prox(const char *mac)
{
    if (!S) return;
    macNorm(S->prox, mac);
    S->proxRssi = 0;
    S->proxMs = 0;
    S->proxBeepAt = 0;
    bump();
}
const char *dash_prox(void) { return S ? S->prox : ""; }
int dash_prox_rssi(void) { return S && S->proxMs && millis() - S->proxMs < 15000 ? S->proxRssi : 0; }

static void proxTick(void)
{
    if (!S->prox[0]) return;
    int r = dash_prox_rssi();
    if (!r) return;
    /* -35 dBm: 120 ms apart, -95 dBm: 1.6 s apart; the pitch rises as it gets closer, on the Recon from
     * 2 kHz up to the piezo's 4 kHz resonance, louder too (it was 1.4 to 2.9 kHz, as on the OUI SPY). */
    int c = r < -95 ? -95 : r > -35 ? -35 : r;
    uint32_t gap = 120 + (uint32_t)((-35 - c) * 1480 / 60);
    uint32_t now = millis();
    if (now - S->proxBeepAt < gap) return;
    S->proxBeepAt = now;
    shell_beep((uint16_t)RB_NOTICE(2000 + (c + 95) * 100 / 3, 1400 + (c + 95) * 25), 25);
}

/* -------------------------------------------------------------- roster */
void dash_tick(void)
{
    if (!S) return;
    static uint32_t s_rosterAt;
    proxTick();
    if (millis() - s_rosterAt < 1000) return;
    s_rosterAt = millis();
    char self[7];
    rbmesh_self_id(self);
    DashNode *me = nodeGet(self, true);
    if (me) {
        me->heardMs = millis();
        me->home = rbmesh_home();
        me->ch = rbmesh_channel();
        String a = rbmesh_alias();
        strlcpy(me->alias, a.c_str(), sizeof(me->alias));
    }
    RbMeshPeer peers[DASH_NODES];
    int n = rbmesh_peers(peers, DASH_NODES);
    uint32_t now = millis();
    for (int i = 0; i < n; ++i) {
        DashNode *d = nodeGet(peers[i].id, true);
        if (!d) continue;
        uint32_t at = now - (uint32_t)peers[i].last * 1000UL;
        if (at > d->heardMs || !d->heardMs) d->heardMs = at;
        bool home = !strcmp(peers[i].role, "home");
        if (home != d->home && strcmp(peers[i].role, "?")) { d->home = home; S->sortDirty = true; }
    }
    bump();
}

double dash_dist_m(double la1, double lo1, double la2, double lo2)
{
    const double R = 6371000.0, k = M_PI / 180.0;
    double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
    double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
    return 2 * R * atan2(sqrt(a), sqrt(1 - a));
}

const char *dash_type_code(uint8_t t)
{
    /* the catch log's names (rb_detlog.cpp): the Detector's own types (UUID, MFR, PFX, PAT) and a
     * mesh sensor's SENSE by name, where this list read OUI for anything past BEACON */
    static const char *k[] = { "OUI", "MAC", "CID", "SVC", "NAME", "META", "PROBE", "BEACON", "UUID", "MFR", "PFX", "PAT", "SENSE" };
    return t < sizeof(k) / sizeof(k[0]) ? k[t] : "OUI";
}

uint32_t dash_version(void) { return S ? S->version : 0; }
