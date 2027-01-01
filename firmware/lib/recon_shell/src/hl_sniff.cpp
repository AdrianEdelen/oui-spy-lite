/**
 * hl_sniff.cpp - the OUI-SPY board's own 2.4 GHz Wi-Fi ears (BOARD_OUISPY_XIAO; ouispy/
 * platformio.ini). On the Recon the C5 hears Wi-Fi for the wardriver, the all-radio capture and
 * the PCAP mode (c5_coscan.cpp); this board has no C5, so its S3 sniffs for them itself.
 *
 * While the wardriver is on (rb_wardrive.cpp), the capture takes 2.4 GHz Wi-Fi (rb_capture.cpp)
 * or the PCAP mode runs (mode_pcap.cpp), and the running mode does not sniff on its own
 * (Flock-You, AXEOFF and Sky Spy keep the radio and their plans), the S3 takes promiscuous mode:
 *  - each access point's beacons and probe responses go to the wardriver (wdWifiFrame), which
 *    keeps one line per device as on the Recon;
 *  - every frame of the types the capture asks for goes to the capture (rb_cap_frame): its PKT
 *    lines (probe requests among them, the app's probe list) and its .pcapng in memory;
 *  - with no capture taking Wi-Fi, each probe request goes to the app's probe list as a PROBE
 *    line of its own (rb_probe_offer: a device's first ask for a network at once, the same ask
 *    once a minute), queued here for the shell loop, which sends it within its next pass; one for
 *    the network a probe hunt hunts (fox_probe.h) is queued every time (fox_probe_wants), and goes
 *    to the hunt too, as a target's frames do (below);
 *  - every frame of the PCAP mode's types on its channels goes to the PCAP mode, through the
 *    point the Recon's C5 feeds (pcap_c5_frame), its settings read through the other
 *    (pcap_c5_config): on the Recon builds that mode leaves capturing to the C5;
 *  - ESP-NOW frames go to the mesh's signal readings (meshSniffRssi), whose own tap (mesh.cpp
 *    rssiTapCb) stands aside while anything holds promiscuous mode;
 *  - every management and data frame FOXHUNTER's target sent (its address 2) goes to the hunt as
 *    the Recon's C5 frames do (fox_hunt.cpp fox_hunt_c5_frame): its signal (fox_feed: the beeps,
 *    the app's FIND IT, the mesh's FOXHUNT TARGET) and the fox track (fox_track_feed), queued here
 *    for the shell loop. A probe hunt's requests (whoever sent them) go to it the same way: the
 *    hunt's channel, then, heard there, its reading (fox_probe_heard: FOXPROBE, held 2 s a device
 *    as the Recon's C5 holds them). The hunt also takes the radio on its own: while Foxhunter hunts
 *    a target its BLE scan does not hear (a phone heard probing, an access point), or a network's
 *    probe requests, the board sniffs for it, data frames too for a target (a probe hunt's are
 *    management frames), looking on every channel until it is heard, then held on its channel,
 *    looked for again after 20 s with nothing there (60 s for a probe hunt): one channel state for
 *    both (hl_sniff_core.h has the rules).
 * It hops the wardriver's channels (wd ch) and the PCAP mode's (all 13 while FOXHUNTER looks for
 * its target), or stays on the channel the capture or the PCAP mode locks, else on FOXHUNTER's
 * target's (or probe hunt's), DWELL_MS (or the PCAP mode's dwell) on each (hs_plan), through
 * rb_wifi_set_channel: the mesh gets its channel back for VISIT_MS every second and while it has
 * urgent work (rb_mesh.cpp's radio share). When it lets go it leaves the filter at "all", as the
 * mesh's tap expects (a mode that sets no filter of its own must see every frame).
 *
 * One radio for everything: these Wi-Fi turns, the BLE scans (capped while a phone is linked,
 * rb_scan.cpp), the phone's link and the mesh all take turns on it, so a sweep of 11 channels
 * takes a couple of seconds, as on the OUI SPY's wardrive build.
 */
#ifdef BOARD_OUISPY_XIAO

#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <string.h>

#include <esp_heap_caps.h>

#include "ouispy_exp.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "fox_probe.h"
#include "fox_track.h"
#endif
#include "hl_sniff_core.h"
#include "link_proto.h"
#include "mesh.h"
#if OUISPY_EXP_PRUNE_SERVICES
#include "pkt_line.h"
#include "rb_ble.h"
#include "rb_out.h"
#endif
#include "probe_gate.h"
#include "rb_buzz.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "rb_capture.h"
#endif
#include "rb_hooks.h"
#include "rb_mesh.h"
#include "rb_modectl.h"
#include "rb_wardrive.h"
#include "shell.h"

#if !OUISPY_EXP_PRUNE_SERVICES
/* FOXHUNTER (mode_foxhunter.cpp): weak, so an image without the mode links. What it hunts comes
 * through fox_probe.cpp (fox_hunt_id: its target's MAC or a probe hunt's key). */
extern bool fox_feed(const char *mac, int rssi) __attribute__((weak));
extern bool fox_tracking(void) __attribute__((weak));
#endif
extern int det_preset_state(const char *name) __attribute__((weak));

#if !OUISPY_EXP_PRUNE_SERVICES
static_assert(HS_FOX_PROBE_LOST_MS == FP_LOCK_MS, "a probe hunt's channel is held as long on both boards");
#endif

#define DWELL_MS 200UL            /* on each channel of the plan (the wardrive build's sweep) */

/* Probe requests heard while no capture takes Wi-Fi: from the Wi-Fi task (rxCb) to the shell
 * loop (probesTick), which offers them to the phone. PSRAM, taken when sniffing starts. */
struct Probe {
    uint8_t sa[6];
    int8_t rssi;
    uint8_t ch;
    uint8_t n;                    /* the network name's bytes, 0 for a wildcard probe */
    uint8_t hunt;                 /* for the network a probe hunt hunts (fox_probe_wants) */
    uint8_t ssid[32];
};
#define PQ_N 32                   /* more than a burst between two passes (5 ms) */
static Probe *s_pq;
static uint32_t s_pqHead, s_pqTail;                       /* waiting: [tail, head) */
static portMUX_TYPE s_pqMux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_probes, s_probesSent, s_probesLost;     /* `wifisniff` */

#if !OUISPY_EXP_PRUNE_SERVICES
/* FOXHUNTER's target's frames: from the Wi-Fi task (foxFrame) to the shell loop (foxTick), which
 * counts them as the hunt's signal. */
struct FoxRx {
    int8_t rssi;
    uint8_t ch;                   /* the channel the radio was on */
    uint8_t ds;                   /* the channel an access point's beacon names, 0 none */
    uint8_t gen;                  /* the target it was held against (s_foxGen) */
};
#define FQ_N 16                   /* more than a busy access point sends between two passes (5 ms) */
static FoxRx s_fq[FQ_N];
static uint32_t s_fqHead, s_fqTail;                       /* waiting: [tail, head) */
static portMUX_TYPE s_foxMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_foxOn;     /* a target to hold frames against */
static uint8_t s_foxMac[6];       /* it (under s_foxMux) */
static uint8_t s_foxGen;          /* a new target: frames held against the last one are dropped */
static char s_foxId[18];          /* the hunt, as fox_hunt_id gives it: a MAC, a probe hunt's key, "" none (shell loop) */
static bool s_foxProbe;           /* ... a probe hunt: the requests for its network, no MAC (shell loop) */
static hs_fox_t s_fox;            /* the hunt on this radio, either kind: its channel (shell loop) */
static bool s_foxWants;           /* the hunt listens on Wi-Fi now: the board sniffs for it */
static bool s_foxAp;              /* ... but a mode's access point keeps the radio (`wifisniff`) */
static uint32_t s_foxFrames, s_foxFed, s_foxDropped;     /* `wifisniff` (heard, dropped: the Wi-Fi task's; fed: the loop's) */
#endif

static bool s_on;                 /* our callback holds promiscuous mode */
static uint16_t s_plan;           /* the channels, bit 0 = channel 1 */
static uint32_t s_filter;         /* the promiscuous filter we set */
static uint32_t s_dwell = DWELL_MS;
static uint8_t s_ch;
static uint32_t s_hopAt;
static uint32_t s_frames, s_beacons, s_pcapFrames;
static volatile uint8_t s_pcapFt;     /* the PCAP mode's frame types (LINK_FT_*), 0 while it does not run */
static volatile uint16_t s_pcapCh;    /* its channels, bit 0 = channel 1 */

extern const char *blue_running_id(void);   /* hl_shell.cpp */

/* The mesh detect (md_bridge.cpp, meshbridge/ only; weak: false in every other image): Wi-Fi Remote ID
 * switched on (`mdetect wifi on`). The board then sniffs channel 6 too, where Remote ID's NAN frames and
 * most beacon Remote ID are, through rb_wifi_set_channel as every plan here: the mesh keeps its visits. */
extern bool md_wifi_rid(void) __attribute__((weak));
static bool ridWifi(void) { return md_wifi_rid && md_wifi_rid(); }
#define RID_CH_BIT (1u << 5)      /* channel 6 */

/* The PCAP mode (mode_pcap.cpp): the two points the Recon's C5 uses (c5_coscan.cpp). */
void pcap_c5_frame(uint8_t phy, uint8_t ch, int8_t rssi, uint8_t rate, const uint8_t *d, uint16_t len) __attribute__((weak));
bool pcap_c5_config(uint8_t *lock, uint16_t *hopmask, uint16_t *dwell, uint8_t *ft) __attribute__((weak));

struct PcapCfg {
    bool on;
    uint8_t lock;                 /* 0 = hop */
    uint16_t mask;                /* the hop's channels, bit 0 = channel 1 */
    uint16_t dwell;
    uint8_t ft;                   /* LINK_FT_* (the mode's bits are the same) */
};

static PcapCfg pcapCfg(void)
{
    PcapCfg c = {};
    c.on = pcap_c5_config && pcap_c5_frame && pcap_c5_config(&c.lock, &c.mask, &c.dwell, &c.ft);
    if (c.on && !c.ft) c.ft = LINK_FT_MGMT | LINK_FT_CTRL | LINK_FT_DATA;
    return c;
}

/* The PCAP mode's channels on this radio: 2.4 GHz, 1-13. */
static uint16_t pcapChannels(const PcapCfg &c)
{
    if (!c.on) return 0;
    if (c.lock >= 1 && c.lock <= 13) return (uint16_t)(1u << (c.lock - 1));
    uint16_t m = (uint16_t)(c.mask & 0x1FFF);
    return m ? m : 0x1FFF;
}

/* The running mode sniffs on its own: it owns promiscuous mode and its channel plan. PCAP does
 * not on this board: on the Recon builds it leaves capturing to the C5, so the S3 captures for it. */
static bool modeSniffs(void)
{
    const char *m = blue_running_id();
    return !strcmp(m, "flock-wifi") || !strcmp(m, "axeoff") || !strcmp(m, "skyspy");
}

static bool capWifi(void)
{
#if !OUISPY_EXP_PRUNE_SERVICES
    return rb_cap_on() && (rb_cap_cfg().radios & 1);
#else
    return false;
#endif
}

/* From the Wi-Fi task: a probe request to offer, [hunt] one for a probe hunt's network too
 * (dropped and counted when the queue is full). */
static void pqPush(const uint8_t *sa, const uint8_t *ssid, size_t n, int8_t rssi, uint8_t ch, bool hunt)
{
    portENTER_CRITICAL(&s_pqMux);
    s_probes++;
#if !OUISPY_EXP_PRUNE_SERVICES
    if (hunt) s_foxFrames++;
#endif
    if (s_pqHead - s_pqTail >= PQ_N) {
        s_probesLost++;
#if !OUISPY_EXP_PRUNE_SERVICES
        if (hunt) s_foxDropped++;
#endif
    } else {
        Probe &p = s_pq[s_pqHead % PQ_N];
        memcpy(p.sa, sa, 6);
        p.rssi = rssi;
        p.ch = ch;
        p.n = (uint8_t)n;
        p.hunt = hunt ? 1 : 0;
        memcpy(p.ssid, ssid, n);
        s_pqHead++;
    }
    portEXIT_CRITICAL(&s_pqMux);
}

static bool pqPop(Probe &o)
{
    portENTER_CRITICAL(&s_pqMux);
    bool any = s_pqHead != s_pqTail;
    if (any) o = s_pq[s_pqTail++ % PQ_N];
    portEXIT_CRITICAL(&s_pqMux);
    return any;
}

#if OUISPY_EXP_PRUNE_SERVICES
static ProbeGateSlot *s_pg;

static bool rb_probe_recent(const uint8_t sa[6], const uint8_t *ssid, size_t n)
{
    const ProbeGateSlot *t = s_pg;
    return t && pg_state(t, pg_key(sa, ssid, n), millis()) == PG_RECENT;
}

static bool rb_probe_offer(const uint8_t sa[6], const uint8_t *ssid, size_t n, int8_t rssi, uint8_t ch)
{
    if (!s_pg) s_pg = (ProbeGateSlot *)heap_caps_calloc(PG_SLOTS, sizeof(ProbeGateSlot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_pg) return false;
    uint32_t key = pg_key(sa, ssid, n), now = millis();
    if (!pg_due(s_pg, key, now, rb_ble_queued())) return false;
    char line[160], a[18], ss[70] = "";
    snprintf(a, sizeof a, "%02X:%02X:%02X:%02X:%02X:%02X", sa[0], sa[1], sa[2], sa[3], sa[4], sa[5]);
    if (n) pkt_json_str(ss, sizeof ss, ssid, (int)n);
    snprintf(line, sizeof line, "PROBE {\"mac\":\"%s\",\"rssi\":%d,\"ch\":%u,\"band\":\"%s\"%s%s%s}", a, rssi, ch,
             ch > 14 ? "5g" : "2g", n ? ",\"ssid\":\"" : "", ss, n ? "\"" : "");
    rb_out.println(line);
    pg_sent(s_pg, key, now);
    return true;
}
#endif

/* Every pass: the probe requests heard since the last, offered to the phone (rb_probe_offer), and
 * a probe hunt's to the hunt, as a target's frames go to it (foxTick): the hunt's channel
 * (hs_fox_frame; a request names no channel of its own) and, heard on it, the hunt's reading
 * (fox_probe_heard: FOXPROBE, held 2 s a device, Foxhunter's signal, the fox track). Those are
 * queued whatever the gate last did with them: the gate takes those alone it has not had within
 * the minute, as it takes the rest. */
static void probesTick(uint32_t now)
{
#if OUISPY_EXP_PRUNE_SERVICES
    (void)now;
#endif
    if (!s_pq) return;
    Probe p;
    for (int i = 0; i < PQ_N && pqPop(p); i++) {
        if (capWifi()) continue;                             /* a capture took Wi-Fi since: its frames carry them */
#if !OUISPY_EXP_PRUNE_SERVICES
        if (p.hunt) {
            /* the name hunted now (one queued for the last hunt's goes to the probe list alone) */
            if (s_foxProbe && fox_probe_wants(p.ssid, p.n) && hs_fox_frame(&s_fox, p.ch, 0, p.rssi, now) &&
                fox_probe_heard(p.sa, p.ssid, p.n, p.rssi, p.ch, false))
                s_foxFed++;
            if (rb_probe_recent(p.sa, p.ssid, p.n)) continue;
        }
#endif
        if (rb_probe_offer(p.sa, p.ssid, p.n, p.rssi, p.ch)) s_probesSent++;
    }
}

#if !OUISPY_EXP_PRUNE_SERVICES
/* From the Wi-Fi task: a frame FOXHUNTER's target sent, queued for the shell loop (dropped and
 * counted when the queue is full). Any other frame costs a 6-byte compare. */
static void foxFrame(const uint8_t *f, int len, int8_t rssi, uint8_t ch)
{
    portENTER_CRITICAL(&s_foxMux);
    bool hit = hs_fox_from(f, (size_t)len, s_foxMac);
    uint8_t gen = s_foxGen;
    portEXIT_CRITICAL(&s_foxMux);
    if (!hit) return;
    uint8_t ds = hs_ds_channel(f, (size_t)len);
    portENTER_CRITICAL(&s_foxMux);
    s_foxFrames++;
    if (s_fqHead - s_fqTail >= FQ_N) {
        s_foxDropped++;
    } else {
        FoxRx &r = s_fq[s_fqHead++ % FQ_N];
        r.rssi = rssi;
        r.ch = ch;
        r.ds = ds;
        r.gen = gen;
    }
    portEXIT_CRITICAL(&s_foxMux);
}

static bool foxPop(FoxRx &o)
{
    portENTER_CRITICAL(&s_foxMux);
    bool any = s_fqHead != s_fqTail;
    if (any) o = s_fq[s_fqTail++ % FQ_N];
    portEXIT_CRITICAL(&s_foxMux);
    return any;
}

/* A mode's access point is up (`webui 1`, its web page): the radio stays on its channel for the
 * phone on it, so FOXHUNTER does not take the radio to hop. */
static bool apUp(void)
{
    wifi_mode_t m = WIFI_MODE_NULL;
    return esp_wifi_get_mode(&m) == ESP_OK && (m == WIFI_MODE_AP || m == WIFI_MODE_APSTA);
}

/* Every pass, first: what FOXHUNTER hunts (fox_probe.h fox_hunt_id: its target's MAC, a probe
 * hunt's key, "" none). A new hunt, or none, starts the channel state over by its kind
 * (hs_fox_reset: a target's frames, held against its MAC from the Wi-Fi task, or a network's probe
 * requests), and the frames still queued for the last target go. */
static void foxSync(void)
{
    char id[18];
    fox_hunt_id(id);
    if (!strcmp(id, s_foxId)) return;
    strlcpy(s_foxId, id, sizeof s_foxId);
    bool probe = fox_probe_on();
    uint8_t m[6];
    bool ok = !probe && hs_parse_mac(id, m);
    portENTER_CRITICAL(&s_foxMux);
    if (ok) memcpy(s_foxMac, m, 6);
    s_foxGen++;
    s_fqTail = s_fqHead;                                      /* the last target's frames go */
    portEXIT_CRITICAL(&s_foxMux);
    s_foxOn = ok;
    s_foxProbe = probe;
    hs_fox_reset(&s_fox, probe ? HS_HUNT_PROBE : HS_HUNT_MAC);
}

/* Every pass: a target's frames since the last pass as the hunt's signal (fox_feed: as the C5's,
 * at most four lines a second to the phone; a probe hunt's requests are probesTick's), and, either
 * hunt, its channel and whether it listens on Wi-Fi (hl_sniff_core.h). */
static void foxTick(uint32_t now)
{
    if (!s_foxOn && !s_foxProbe) {                            /* no hunt */
        s_foxWants = s_foxAp = false;
        return;
    }
    FoxRx r;
    for (int i = 0; i < FQ_N && foxPop(r); i++) {
        if (r.gen != s_foxGen || !hs_fox_frame(&s_fox, r.ch, r.ds, r.rssi, now)) continue;
        if (fox_feed && fox_feed(s_foxId, r.rssi)) {
            s_foxFed++;
            fox_track_feed(FT_WIFI, r.rssi);                  /* counted: on the track too */
        }
    }
    hs_fox_tick(&s_fox, now);
    bool listens = hs_fox_listens(&s_fox, fox_tracking && fox_tracking());   /* a probe hunt: always */
    s_foxAp = listens && apUp();
    s_foxWants = listens && !s_foxAp;
}
#endif

/* Live 2.4 GHz Wi-Fi Flock/ALPR and Police detection alongside Detector + wd. */
struct WifiHit {
    uint8_t mac[6];
    int8_t rssi;
    uint8_t cat;          /* RB_CAT_FLOCK or RB_CAT_POLICE */
    char match[18];
    char desc[40];
};
#define WFQ_N 16
static WifiHit s_wfq[WFQ_N];
static volatile uint32_t s_wfqHead, s_wfqTail;
static portMUX_TYPE s_wfqMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_wifiFlockOn = true, s_wifiPoliceOn = true;
static uint32_t s_wifiPresetMs;

struct WifiSeen { uint8_t mac[6]; uint32_t ms; };
static WifiSeen s_wfSeen[32];
static uint8_t s_wfSeenNext;

static bool wfOuiEq(const uint8_t *mac, const uint8_t oui[3]) {
    return mac[0] == oui[0] && mac[1] == oui[1] && mac[2] == oui[2];
}

static bool wfFindSsid(const uint8_t *f, int len, uint8_t sub, const uint8_t **ss, size_t *sn) {
    int off = (sub == 4) ? 24 : (sub == 8 || sub == 5) ? 36 : -1;
    if (off < 0 || off + 2 > len) return false;
    while (off + 2 <= len) {
        uint8_t id = f[off];
        uint8_t el = f[off + 1];
        if (off + 2 + el > len) return false;
        if (id == 0) {
            if (el > 32) return false;
            *ss = f + off + 2;
            *sn = el;
            return true;
        }
        off += 2 + el;
    }
    return false;
}

static bool wfSsidHasCi(const uint8_t *ss, size_t sn, const char *needle) {
    size_t nl = strlen(needle);
    if (!nl || sn < nl) return false;
    for (size_t i = 0; i + nl <= sn; ++i) {
        size_t k = 0;
        for (; k < nl; ++k) {
            uint8_t a = ss[i + k], b = (uint8_t)needle[k];
            if (a >= 'A' && a <= 'Z') a = (uint8_t)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (uint8_t)(b + 32);
            if (a != b) break;
        }
        if (k == nl) return true;
    }
    return false;
}

static void wfPush(const uint8_t *mac, int8_t rssi, uint8_t cat, const char *match, const char *desc) {
    portENTER_CRITICAL(&s_wfqMux);
    uint32_t h = s_wfqHead;
    uint32_t t = s_wfqTail;
    bool queued = false;
    for (uint32_t i = t; i != h; ++i) {
        if (!memcmp(s_wfq[i % WFQ_N].mac, mac, 6)) {
            queued = true;
            break;
        }
    }
    if (!queued && (h - t) < WFQ_N) {
        WifiHit &w = s_wfq[h % WFQ_N];
        memcpy(w.mac, mac, 6);
        w.rssi = rssi;
        w.cat = cat;
        strlcpy(w.match, match, sizeof(w.match));
        strlcpy(w.desc, desc, sizeof(w.desc));
        s_wfqHead = h + 1;
    }
    portEXIT_CRITICAL(&s_wfqMux);
}

static void wfCheckMgmt(const uint8_t *f, int len, uint8_t sub, int8_t rssi) {
    if ((!s_wifiFlockOn && !s_wifiPoliceOn) || len < 24 || rssi < -95) return;
    const uint8_t *mac = f + 10;  /* addr2: transmitter */
    if (s_wifiFlockOn) {
        static const uint8_t k_exactFlock[][3] = {
            { 0xB4, 0x1E, 0x52 }, { 0x58, 0x8E, 0x81 }, { 0x82, 0x6B, 0xF2 },
            { 0x00, 0xBF, 0x15 }, { 0x0C, 0xBF, 0x15 }, /* Genetec ALPR */
        };
        for (size_t i = 0; i < sizeof(k_exactFlock) / sizeof(k_exactFlock[0]); ++i) {
            if (wfOuiEq(mac, k_exactFlock[i])) {
                wfPush(mac, rssi, RB_CAT_FLOCK, i >= 3 ? "genetec_oui" : "flock_oui",
                       i >= 3 ? "Genetec ALPR (Wi-Fi)" : "Flock ALPR camera (Wi-Fi)");
                return;
            }
        }
        const uint8_t *ss = nullptr;
        size_t sn = 0;
        bool hasSsid = wfFindSsid(f, len, sub, &ss, &sn);
        if (hasSsid && sn > 0) {
            if (wfSsidHasCi(ss, sn, "flock") || wfSsidHasCi(ss, sn, "penguin") ||
                wfSsidHasCi(ss, sn, "fs ext battery") || wfSsidHasCi(ss, sn, "pigvision")) {
                wfPush(mac, rssi, RB_CAT_FLOCK, "flock_ssid", "Flock Wi-Fi SSID");
                return;
            }
        }
        /* Signature QCA9377 LOWI wildcard probe burst across community Flock OUIs */
        if (sub == 4 && (!hasSsid || sn == 0)) {
            static const uint8_t k_probeFlock[][3] = {
                { 0x70, 0xC9, 0x4E }, { 0x3C, 0x91, 0x80 }, { 0xD8, 0xF3, 0xBC }, { 0x80, 0x30, 0x49 },
                { 0xB8, 0x35, 0x32 }, { 0x14, 0x5A, 0xFC }, { 0x74, 0x4C, 0xA1 }, { 0x08, 0x3A, 0x88 },
                { 0x9C, 0x2F, 0x9D }, { 0xC0, 0x35, 0x32 }, { 0x94, 0x08, 0x53 }, { 0xE4, 0xAA, 0xEA },
                { 0xF4, 0x6A, 0xDD }, { 0xE0, 0x0A, 0xF6 }, { 0x24, 0xB2, 0xB9 }, { 0x00, 0xF4, 0x8D },
                { 0xD0, 0x39, 0x57 }, { 0xE8, 0xD0, 0xFC }, { 0xE0, 0x4F, 0x43 }, { 0xB8, 0x1E, 0xA4 },
                { 0x70, 0x08, 0x94 }, { 0xEC, 0x1B, 0xBD }, { 0x3C, 0x71, 0xBF }, { 0x58, 0x00, 0xE3 },
                { 0x90, 0x35, 0xEA }, { 0x5C, 0x93, 0xA2 }, { 0x64, 0x6E, 0x69 }, { 0x48, 0x27, 0xEA },
                { 0xA4, 0xCF, 0x12 }, { 0x14, 0xB5, 0xCD },
            };
            for (size_t i = 0; i < sizeof(k_probeFlock) / sizeof(k_probeFlock[0]); ++i) {
                if (wfOuiEq(mac, k_probeFlock[i])) {
                    wfPush(mac, rssi, RB_CAT_FLOCK, "flock_probe", "Flock ALPR camera (Wi-Fi)");
                    return;
                }
            }
        }
    }
    if (s_wifiPoliceOn) {
        static const struct { uint8_t oui[3]; const char *desc; } k_police[] = {
            { { 0x00, 0x1D, 0x96 }, "WatchGuard cam (Wi-Fi)" },
            { { 0x00, 0x23, 0xBD }, "Digital Ally cam (Wi-Fi)" },
            { { 0x00, 0x09, 0xBC }, "Utility BodyWorn (Wi-Fi)" },
            { { 0x00, 0x16, 0xED }, "Utility BodyWorn (Wi-Fi)" },
            { { 0xD4, 0x11, 0xD6 }, "ShotSpotter sensor (Wi-Fi)" },
        };
        for (size_t i = 0; i < sizeof(k_police) / sizeof(k_police[0]); ++i) {
            if (wfOuiEq(mac, k_police[i].oui)) {
                wfPush(mac, rssi, RB_CAT_POLICE, "police_oui", k_police[i].desc);
                return;
            }
        }
    }
}

static void wfTick(uint32_t now) {
    if (now - s_wifiPresetMs >= 2000 || s_wifiPresetMs == 0) {
        s_wifiPresetMs = now;
        if (det_preset_state) {
            int f = det_preset_state("flock");
            int p = det_preset_state("police");
            if (f >= 0) s_wifiFlockOn = (f > 0);
            if (p >= 0) s_wifiPoliceOn = (p > 0);
        }
    }
    for (int k = 0; k < 4; ++k) {
        WifiHit w;
        portENTER_CRITICAL(&s_wfqMux);
        if (s_wfqTail == s_wfqHead) { portEXIT_CRITICAL(&s_wfqMux); return; }
        w = s_wfq[s_wfqTail % WFQ_N];
        s_wfqTail++;
        portEXIT_CRITICAL(&s_wfqMux);

        bool recent = false;
        for (int i = 0; i < 32; ++i) {
            if (s_wfSeen[i].ms && !memcmp(s_wfSeen[i].mac, w.mac, 6) && (now - s_wfSeen[i].ms) < 30000) {
                recent = true;
                break;
            }
        }
        if (recent) continue;
        memcpy(s_wfSeen[s_wfSeenNext].mac, w.mac, 6);
        s_wfSeen[s_wfSeenNext].ms = now ? now : 1;
        s_wfSeenNext = (uint8_t)((s_wfSeenNext + 1) & 31);

        char macStr[18];
        snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
                 w.mac[0], w.mac[1], w.mac[2], w.mac[3], w.mac[4], w.mac[5]);
        rb_detection(macStr, w.match, w.desc, w.rssi, 0, true);
        if (rb_buzz_cat_on(w.cat)) shell_sound_cat(w.cat);
    }
}

static void rxCb(void *buf, wifi_promiscuous_pkt_type_t type)
{
    const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
    const uint8_t *f = pkt->payload;
    int len = (int)pkt->rx_ctrl.sig_len - 4;                 /* the frame without its FCS */
    if (len < 10) return;                                     /* shorter than an ACK */
    int8_t rssi = (int8_t)pkt->rx_ctrl.rssi;
    uint8_t ch = (uint8_t)pkt->rx_ctrl.channel;
    s_frames++;
#if !OUISPY_EXP_PRUNE_SERVICES
    if (s_foxOn) foxFrame(f, len, rssi, ch);                  /* FOXHUNTER's target: any frame it sent */
#endif
    if (type == WIFI_PKT_MGMT && len >= 24) {
        /* ESP-NOW (vendor action, Espressif): the mesh's signal readings, nothing else */
        if (f[0] == 0xD0 && len >= 28 && f[24] == 0x7F && f[25] == 0x18 && f[26] == 0xFE && f[27] == 0x34) {
            meshSniffRssi(f + 10, rssi);
            return;
        }
        if (ridWifi()) rb_rid_wifi(f, len, rssi);             /* the mesh detect's Wi-Fi Remote ID: beacons, NAN */
        uint8_t sub = f[0] >> 4;
        if (sub == 8 || sub == 5 || sub == 4) wfCheckMgmt(f, len, sub, rssi);
        if ((sub == 8 || sub == 5) && wdOn()) {               /* beacon, probe response */
            s_beacons++;
            wdWifiFrame(f, len, sub, rssi, ch);
        }
        /* a probe request, for the phone's probe list while no capture takes Wi-Fi (the
         * capture's PKT lines carry it then); a burst's repeats stop here */
        const uint8_t *ss;
        size_t sn;
        if (sub == 4 && s_pq && !capWifi() && pg_probe_ssid(f, (size_t)len, &ss, &sn)) {
#if !OUISPY_EXP_PRUNE_SERVICES
            bool hunt = fox_probe_wants(ss, sn);             /* a probe hunt's network: every one, for the hunt */
#else
            bool hunt = false;
#endif
            if (hunt || !rb_probe_recent(f + 10, ss, sn)) pqPush(f + 10, ss, sn, rssi, ch, hunt);
        }
    }
#if !OUISPY_EXP_PRUNE_SERVICES
    if (len >= 24 && capWifi()) rb_cap_frame(LINK_PHY_WIFI, ch, rssi, (uint8_t)pkt->rx_ctrl.rate, f, (uint16_t)len);
#endif
    uint8_t ft = s_pcapFt;
    if (ft && ch >= 1 && ch <= 13 && (s_pcapCh & (1u << (ch - 1)))) {
        uint8_t t = type == WIFI_PKT_MGMT ? LINK_FT_MGMT : type == WIFI_PKT_CTRL ? LINK_FT_CTRL : LINK_FT_DATA;
        if (ft & t) {
            s_pcapFrames++;
            pcap_c5_frame(0, ch, rssi, (uint8_t)pkt->rx_ctrl.rate, f, (uint16_t)len);
        }
    }
}

/* Management frames always (the wardriver's, the mesh's readings), the control and data frames
 * the capture or the PCAP mode asks for, and data frames while FOXHUNTER listens for a target (a
 * station's: who sent them is all it reads, as the Recon's C5 takes for it; a probe hunt's
 * requests are management frames). Not while a capture takes Wi-Fi: every frame let through is the
 * capture's then (rb_cap_frame), so only the types it asks for. */
static uint32_t filterMask(const PcapCfg &pc)
{
    uint8_t ft = 0;
#if !OUISPY_EXP_PRUNE_SERVICES
    if (capWifi()) ft |= rb_cap_cfg().ft;
    else if (s_foxWants && !s_foxProbe) ft |= LINK_FT_DATA;
#endif
    if (pc.on) ft |= pc.ft;
    uint32_t mask = WIFI_PROMIS_FILTER_MASK_MGMT;
    if (ft & LINK_FT_CTRL) mask |= WIFI_PROMIS_FILTER_MASK_CTRL;
    if (ft & LINK_FT_DATA) mask |= WIFI_PROMIS_FILTER_MASK_DATA;
    return mask;
}

static void setFilter(uint32_t mask)
{
    s_filter = mask;
    wifi_promiscuous_filter_t f = { .filter_mask = mask };
    esp_wifi_set_promiscuous_filter(&f);
}

static bool wifiDetWants(void) { return (s_wifiFlockOn || s_wifiPoliceOn) && !strcmp(blue_running_id(), "detector"); }

/* The capture's or the PCAP mode's lock, FOXHUNTER's target's channel, else the hops (hs_plan). */
static uint16_t plan(const PcapCfg &pc)
{
    bool cap = capWifi();
    uint16_t wd = (uint16_t)((wdOn() ? wdMask2g() : 0) | (ridWifi() ? RID_CH_BIT : 0));
    if (!wd && wifiDetWants()) wd = 0x07FF;                  /* channels 1-11 for Wi-Fi Flock/Police detection */
#if !OUISPY_EXP_PRUNE_SERVICES
    return hs_plan(cap, cap ? rb_cap_cfg().lock : 0, pc.on ? pc.lock : 0, wd, pcapChannels(pc),
                   s_foxWants ? hs_fox_plan(&s_fox) : 0);
#else
    return hs_plan(cap, 0, pc.on ? pc.lock : 0, wd, pcapChannels(pc), 0);
#endif
}

static void hop(uint32_t now)
{
    s_hopAt = now;
    s_ch = hs_next_ch(s_plan, s_ch);
    rb_wifi_set_channel(s_ch, WIFI_SECOND_CHAN_NONE);
}

static void start(uint32_t now, const PcapCfg &pc)
{
    wifi_mode_t m = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&m) != ESP_OK || m == WIFI_MODE_NULL) {   /* the mesh off: Wi-Fi is ours to start */
        WiFi.persistent(false);
        WiFi.mode(WIFI_STA);
    }
    if (!s_pq) s_pq = (Probe *)heap_caps_malloc(PQ_N * sizeof(Probe), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_plan = plan(pc);
    setFilter(filterMask(pc));
    esp_wifi_set_promiscuous_rx_cb(rxCb);
    esp_wifi_set_promiscuous(true);
    s_on = true;
    s_ch = 0;
    hop(now);
    if ((bool)::Serial) {
        char what[48] = "";
        if (wdOn()) strlcat(what, "wardrive", sizeof what);
        if (ridWifi()) strlcat(what, *what ? ", remote id" : "remote id", sizeof what);
#if !OUISPY_EXP_PRUNE_SERVICES
        if (capWifi()) strlcat(what, *what ? ", capture" : "capture", sizeof what);
#endif
        if (pc.on) strlcat(what, *what ? ", pcap" : "pcap", sizeof what);
#if !OUISPY_EXP_PRUNE_SERVICES
        if (s_foxWants && !s_foxProbe) strlcat(what, *what ? ", fox" : "fox", sizeof what);
        if (s_foxWants && s_foxProbe) strlcat(what, *what ? ", probe hunt" : "probe hunt", sizeof what);
#endif
        if (wifiDetWants()) strlcat(what, *what ? ", wifi det" : "wifi det", sizeof what);
        ::Serial.printf("[WIFI] the board sniffs 2.4 GHz itself (%s)\n", what);
    }
}

/* Gives promiscuous mode back: the filter at "all" (the mesh's tap and the modes expect it). */
static void stop(bool owned)
{
    s_on = false;
    if (!owned) return;                                        /* a mode took it: it is the mode's now */
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    wifi_promiscuous_filter_t all = { .filter_mask = WIFI_PROMIS_FILTER_MASK_ALL };
    esp_wifi_set_promiscuous_filter(&all);
    if ((bool)::Serial) ::Serial.println("[WIFI] the board's own sniffing stopped");
}

/* From the shell's service tick (hl_shell.cpp). */
void hl_sniff_tick(void)
{
    uint32_t now = millis();
#if !OUISPY_EXP_PRUNE_SERVICES
    foxSync();                                                 /* the hunt first: a probe hunt's requests below are its */
#endif
    probesTick(now);
#if !OUISPY_EXP_PRUNE_SERVICES
    foxTick(now);
#endif
    wfTick(now);
    PcapCfg pc = pcapCfg();
    s_pcapCh = pcapChannels(pc);
    s_pcapFt = pc.on ? pc.ft : 0;
    s_dwell = pc.on ? (pc.dwell < 50 ? 50 : pc.dwell > 1000 ? 1000 : pc.dwell) : DWELL_MS;
    bool sniffs = modeSniffs();
#if !OUISPY_EXP_PRUNE_SERVICES
    bool want = (wdOn() || capWifi() || pc.on || s_foxWants || ridWifi() || wifiDetWants()) && !sniffs;
#else
    bool want = (wdOn() || pc.on || ridWifi() || wifiDetWants()) && !sniffs;
#endif
    if (s_on) {
        bool held = false;
        esp_wifi_get_promiscuous(&held);
        if (!held) s_on = false;                               /* a mode's release dropped it: taken again below */
    }
    if (want && !s_on) {
        start(now, pc);
        return;
    }
    if (!want && s_on) {
        stop(!sniffs);
        return;
    }
    if (!s_on) return;
    uint32_t fm = filterMask(pc);
    if (fm != s_filter) setFilter(fm);                         /* the capture's or the PCAP mode's frame types, or FOXHUNTER's, changed */
    uint16_t p = plan(pc);
    if (p != s_plan) {                                         /* wd ch, cap ch, the PCAP mode's channels, FOXHUNTER's or the switches changed */
        s_plan = p;
        hop(now);
        return;
    }
    if (now - s_hopAt >= s_dwell && (s_plan & (s_plan - 1))) hop(now);   /* more than one channel: next */
}

#if !OUISPY_EXP_PRUNE_SERVICES
/* FOXHUNTER on this radio for `wifisniff`, a target or a probe hunt: off (no hunt), ble (its target
 * is a Bluetooth device the BLE scan hears), ap (a mode's access point keeps the radio), look
 * (looked for on every channel), or its channel. */
static const char *foxState(char *buf, size_t n)
{
    if (!s_foxOn && !s_foxProbe) return "off";
    if (s_fox.kind == HS_FOX_BLE) return "ble";
    if (s_foxAp) return "ap";
    if (!s_fox.ch) return "look";
    snprintf(buf, n, "%u", (unsigned)s_fox.ch);
    return buf;
}
#endif

/* `wifisniff`: what the board's own Wi-Fi sniffing is doing (hl_shell.cpp's console). */
void hl_sniff_status(void)
{
    bool pcap = pcapCfg().on;
#if !OUISPY_EXP_PRUNE_SERVICES
    char fch[8];
    ::Serial.printf("OK wifisniff %s ch %u plan %04X dwell %lu frames %lu beacons %lu pcap %lu probes %lu sent %lu lost %lu "
                    "fox %s heard %lu fed %lu dropped %lu (wd %s, capture %s, pcap %s, probe hunt %s, mode sniffs %s)\n",
                    s_on ? "on" : "off", (unsigned)s_ch, (unsigned)s_plan, (unsigned long)s_dwell, (unsigned long)s_frames,
                    (unsigned long)s_beacons, (unsigned long)s_pcapFrames, (unsigned long)s_probes, (unsigned long)s_probesSent,
                    (unsigned long)s_probesLost, foxState(fch, sizeof fch), (unsigned long)s_foxFrames, (unsigned long)s_foxFed,
                    (unsigned long)s_foxDropped, wdOn() ? "on" : "off", capWifi() ? "on" : "off", pcap ? "on" : "off",
                    fox_probe_on() ? "on" : "off", modeSniffs() ? "yes" : "no");
#else
    ::Serial.printf("OK wifisniff %s ch %u plan %04X dwell %lu frames %lu beacons %lu pcap %lu probes %lu sent %lu lost %lu "
                    "fox off heard 0 fed 0 dropped 0 (wd %s, capture off, pcap %s, probe hunt off, mode sniffs %s)\n",
                    s_on ? "on" : "off", (unsigned)s_ch, (unsigned)s_plan, (unsigned long)s_dwell, (unsigned long)s_frames,
                    (unsigned long)s_beacons, (unsigned long)s_pcapFrames, (unsigned long)s_probes, (unsigned long)s_probesSent,
                    (unsigned long)s_probesLost, wdOn() ? "on" : "off", pcap ? "on" : "off",
                    modeSniffs() ? "yes" : "no");
#endif
}

#endif  // BOARD_OUISPY_XIAO
