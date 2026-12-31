/**
 * c5_coscan.cpp - the Recon's C5 as the S3's second scanner. See c5_coscan.h.
 */
#include <Arduino.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <driver/adc.h>
#include <esp_adc_cal.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_rom_sys.h>
#include <string.h>

#include "c5_coscan.h"
#include "ms_time.h"
#include "app_siggen.h"
#include "batt_core.h"
#include "fox_hunt.h"
#include "fox_probe.h"
#include "haptic.h"
#include "c5_ota.h"
#include "link_ota.h"
#include "mesh_ota.h"
#include "link_proto.h"
#include "mode_iface.h"
#include "freedriver.h"
#include "probe_gate.h"
#include "rb_hooks.h"
#include "rb_wardrive.h"
#include "rb_gps.h"
#include "rb_capture.h"
#include "rb_scan.h"
#include "sdr_link.h"
#include "sensors.h"
#include "sd_log.h"
#include "shell.h"
#include "talk.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

/* The PCAP mode's side (mode_pcap.cpp); absent in images without PCAP. */
void pcap_c5_frame(uint8_t phy, uint8_t ch, int8_t rssi, uint8_t rate, const uint8_t *d, uint16_t len)
    __attribute__((weak));
bool pcap_c5_config(uint8_t *lock, uint16_t *hopmask, uint16_t *dwell, uint8_t *ft) __attribute__((weak));

#define FPV_OFF_MS     5000     /* FPV closed this long: the C5 goes back to scanning */
#define BOOT_HOLD_MS   7000     /* after a slot switch: wait this long at most for the image asked for */
#define HOLD_AHEAD_MAX 60000UL  /* holdUntil is never set further ahead (ms_time.h: a hold long over stays over) */
#define SCAN_ALIVE_MS  4500     /* the scanner sends STAT every 2 s, C5VRX its BAT line every 2 s */
#define VIDEO_LIVE_MS  1500     /* C5VRX sends INFO every frame */
#define MAX_REC        96
#define FRAME_MAX      2400

enum { K_UNKNOWN, K_VRX, K_SCAN };

/* What the S3 knows about a filter record it sent (index = the C5's fi). */
struct Rec { uint8_t ft; char match[18]; char desc[40]; };

/* Everything in PSRAM. */
struct Co {
    /* slots */
    int8_t vrxSlot, scanSlot, runSlot;
    uint32_t statusAge;
    char statusTxt[C5_STATUS_MAX];
    /* the scanner */
    uint32_t scanMs;                 /* last STAT */
    uint32_t vrxMs;                  /* C5VRX's last BAT line: it runs, streaming or not */
    int stRole;                      /* role and list crc the C5 reports */
    uint32_t stCrc;
    uint32_t stUp;                   /* its uptime as last said: lower means it restarted */
    bool stNew;                      /* restarted since its role was sent: send it again */
    uint32_t statPrintMs;
    char stat[LINK_PAYLOAD_MAX + 1];
    /* what we asked for */
    uint8_t role;
    link_scan_role_t cfg;
    uint32_t roleSentMs;
    uint32_t listCrc;
    uint16_t listCount;
    uint8_t listBytes[3072];
    uint16_t listLen;
    uint32_t listBuiltMs;
    Rec recs[MAX_REC];
    uint8_t det[4096];               /* the Detector's records, scratch */
    /* FPV switching */
    bool want, wantInit;
    uint32_t wantChangedMs, holdUntil, queryAt, idleSentMs;
    int8_t bootKind;                 /* the image a switch under way is for (K_*), K_UNKNOWN none */
    /* frame reassembly */
    uint16_t fid, fcap, fgot;
    bool fon;
    link_frame_hdr_t fh;
    uint8_t frame[FRAME_MAX];
    /* alerts: one toast per address a minute */
    struct { char mac[18]; uint32_t ms; } alerted[32];
    /* probe requests (on_probe): when the scanner last said it sends them, and what came */
    uint32_t prMs, prIn, prSent;
};
static Co *s_co;

static Co *co(void)
{
    if (!s_co) {
        s_co = (Co *)heap_caps_calloc(1, sizeof(Co), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_co) {
            s_co->vrxSlot = s_co->scanSlot = s_co->runSlot = -1;
            s_co->stRole = -1;
            s_co->role = 0xff;
        }
    }
    return s_co;
}

static uint32_t crc32_upd(uint32_t c, const uint8_t *p, size_t n)
{
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* ------------------------------------------------------------- slots */
static void read_status(Co *c)
{
    char *txt = c->statusTxt;
    uint32_t age;
    if (!c5OtaStatus(txt, sizeof(c->statusTxt), &age)) {
        /* nothing heard since a switch (c5_ota.cpp forgets the old image's status): what it
         * runs is not known; what its slots hold is */
        c->runSlot = -1;
        c->statusAge = UINT32_MAX;
        return;
    }
    c->statusAge = age;
    JsonDocument doc;
    if (deserializeJson(doc, txt)) return;
    c->runSlot = doc["run"] | -1;
    c->vrxSlot = c->scanSlot = -1;
    for (int s = 0; s < (int)LINK_OTA_SLOTS; ++s) {
        static const char *const k_key[] = { "s0", "s1", "s2" };
        const char *kind = doc[k_key[s]]["kind"] | "";
        const char *app = doc[k_key[s]]["app"] | "";
        /* C5VRX builds before the kind marker report kind "": its app name */
        if (!strcmp(kind, "reconvrx") || !strcmp(app, "c5vrx3")) c->vrxSlot = s;
        else if (!strcmp(kind, "reconrid")) c->scanSlot = s;
    }
}

static int running_kind(Co *c, uint32_t now)
{
    if (c->scanMs && now - c->scanMs < SCAN_ALIVE_MS) return K_SCAN;
    if (shell_have_info && now - shell_info_ms < VIDEO_LIVE_MS) return K_VRX;
    /* an idle C5VRX (FPV closed, the lease running) sends no INFO but its BAT line, which also
     * keeps the link from going quiet, so no query refreshes its status below */
    if (c->vrxMs && now - c->vrxMs < SCAN_ALIVE_MS) return K_VRX;
    if (c->runSlot >= 0 && c->statusAge < 90000) {
        if (c->runSlot == c->vrxSlot) return K_VRX;
        if (c->runSlot == c->scanSlot) return K_SCAN;
    }
    return K_UNKNOWN;
}

/* Into another slot: BOOT goes again until the C5 answers (c5_ota.cpp), and the switch is over
 * as soon as the image asked for is heard (coscan_tick), BOOT_HOLD_MS at most; one not heard by
 * then is asked for again. */
static void boot_slot(Co *c, int slot, int kind, const char *why, uint32_t now)
{
    if (slot < 0 || c5OtaBusy() || c5OtaBootPending() >= 0) return;
    Serial.printf("[C5] co-scan: %s, booting C5 slot %d\n", why, slot);
    c5OtaBootAuto((uint8_t)slot);
    c->bootKind = (int8_t)kind;
    c->holdUntil = now + BOOT_HOLD_MS;
    c->scanMs = 0;
    c->vrxMs = 0;
    c->stRole = -1;
}

/* --------------------------------------------------------- the role */
static bool c5_sends_probes(const Co *c);

/* FOXHUNTER's probe hunt (fox_probe.h) while the scanner sends every probe request it hears (PROBE
 * packets, in every role): the C5 hears Wi-Fi alone, 2.4 and 5 GHz (no 802.15.4 turns), and for
 * FP_LOCK_MS after the hunted name was last heard it sits on that channel (*ch; 0 hop): a device
 * scanning asks on every channel it scans, so one channel held hears each of its scans, where a hop
 * hears only those that cross it. Over the link as it is: the PCAP role locked on the channel with
 * no frame types (nothing but the PROBE packets comes), else the survey's role with its bands. A
 * scanner that sends no PROBE packets (an older image) is left as it was: its survey's DEV lines
 * name a device once a minute, and those are all the hunt has (probe_from_dev). */
static bool probe_focus(uint8_t *ch)
{
    *ch = 0;
    if (!s_co || !c5_sends_probes(s_co) || !fox_probe_on()) return false;
    *ch = fox_probe_lock_ch();
    return true;
}
static uint8_t s_probeLock;                         /* desired_role's channel for desired_cfg (the same pass), 0 none */

static uint8_t desired_role(void)
{
    s_probeLock = 0;
    if (siggen_c5_wanted()) return LINK_ROLE_SIGGEN;   /* SIGGEN (app_siggen.cpp): the scanner as a signal generator */
    if (rb_cap_on()) return LINK_ROLE_PCAP;        /* capture: every frame, whatever the mode */
    uint8_t fb, fl;
    if (fox_hunt_c5_focus(&fb, &fl)) return LINK_ROLE_PCAP;   /* FOXHUNTER on a Wi-Fi / Zigbee device: its frames */
    uint8_t pch;
    if (probe_focus(&pch) && pch) {                /* FOXHUNTER's probe hunt: the channel its name was heard on */
        s_probeLock = pch;
        return LINK_ROLE_PCAP;
    }
    int i = ModeManager::activeIndex();
    if (i < 0) return LINK_ROLE_SURVEY;
    const char *id = ModeManager::at(i).id;
    if (!strcmp(id, "detector")) return LINK_ROLE_DETECT;
    if (!strcmp(id, "pcap")) return LINK_ROLE_PCAP;
    if (!strcmp(id, "skyspy")) return LINK_ROLE_RID;
    return LINK_ROLE_SURVEY;
}

static void desired_cfg(uint8_t role, link_scan_role_t *r)
{
    memset(r, 0, sizeof(*r));
    r->bands = LINK_BAND_ALL;
    r->ft = LINK_FT_MGMT | LINK_FT_CTRL | LINK_FT_DATA;
    r->snap = 256;
    r->hop2g = 0x1fff;
    r->dwell = 100;
    uint8_t lock, ft;
    uint16_t mask, dwell;
    if (wdOn()) {                                   /* wardrive, next to the mode: its 2.4 GHz plan */
        r->flags |= LINK_SF_WARDRIVE;
        r->hop2g = wdMask2g() ? wdMask2g() : 0x1fff;
    }
    r->flags |= rb_scan_c5_flags();                 /* the S3's BLE scans run here (rb_scan.cpp) */
    /* every probe request heard, whatever the role, for the phone (on_probe); a capture that
     * takes Wi-Fi has them in its own frames (rb_capture.cpp) */
    if (!(rb_cap_on() && (rb_cap_cfg().radios & 3))) r->flags |= LINK_SF_PROBES;
    uint8_t fb, fl;
    if (role == LINK_ROLE_PCAP && !rb_cap_on() && fox_hunt_c5_focus(&fb, &fl)) {
        /* FOXHUNTER's target (fox_hunt.cpp): its band, its Wi-Fi channel held, frame headers only
         * (who sent it is all the hunt reads), no control frames */
        r->bands = fb;
        r->lock = fl;
        r->ft = LINK_FT_MGMT | LINK_FT_DATA;
        r->snap = 32;
        return;
    }
    /* FOXHUNTER's probe hunt (probe_focus): the channel desired_role picked in this pass, held with
     * no frame types (its requests come as PROBE packets, nothing else); else Wi-Fi's bands alone */
    uint8_t pch;
    if (role == LINK_ROLE_PCAP && s_probeLock && !rb_cap_on()) {
        r->bands = s_probeLock > 14 ? LINK_BAND_5G : LINK_BAND_2G;
        r->lock = s_probeLock;
        r->ft = 0;
        r->snap = 32;
        return;
    }
    if (role == LINK_ROLE_SURVEY && probe_focus(&pch)) r->bands = LINK_BAND_2G | LINK_BAND_5G;
    if (role == LINK_ROLE_PCAP && rb_cap_on()) {   /* PCAP (the all-radio capture): its settings */
        const RbCapCfg &k = rb_cap_cfg();
        r->bands = (k.radios & 1 ? LINK_BAND_2G : 0) | (k.radios & 2 ? LINK_BAND_5G : 0) | (k.radios & 4 ? LINK_BAND_154 : 0);
        if (!r->bands) r->bands = LINK_BAND_2G;
        r->lock = k.lock;
        r->ft = k.ft;
        r->dwell = k.dwell;
    } else if (role == LINK_ROLE_PCAP && pcap_c5_config && pcap_c5_config(&lock, &mask, &dwell, &ft)) {
        r->lock = lock;
        r->hop2g = mask ? mask : 0x1fff;
        r->dwell = dwell < 50 ? 50 : dwell > 1000 ? 1000 : dwell;
        r->ft = ft ? ft : r->ft;
    }
}

static uint8_t hexnib(char ch)
{
    return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : 0xff;
}

static bool hexbytes(const char *s, int n, uint8_t *out)
{
    for (int i = 0; i < n; ++i) {
        uint8_t h = hexnib(s[2 * i]), l = hexnib(s[2 * i + 1]);
        if (h > 15 || l > 15) return false;
        out[i] = (uint8_t)(h << 4 | l);
    }
    return true;
}

/* The Detector's filters as the C5's records: OUI and MAC match Wi-Fi
 * transmitters / BSSIDs (and 802.15.4 EUI-64 OUIs), NAME matches SSIDs. */
static void build_list(Co *c)
{
    c->listLen = 0;
    c->listCount = 0;
    c->listCrc = 0;
    int n = rb_det_filters_records(c->det, sizeof(c->det), true);
    for (int o = 0; n > 0 && o + 4 <= n;) {
        uint8_t type = c->det[o], idLen = c->det[o + 2], dLen = c->det[o + 3];
        const char *id = (const char *)c->det + o + 4;
        const char *desc = id + idLen;
        o += 4 + idLen + dLen;
        if (o > n) break;
        uint8_t lt, b[32], bn = 0, ft;
        char match[18];
        if (type == RB_FT_OUI && idLen == 6 && hexbytes(id, 3, b)) {
            lt = LINK_LF_OUI; bn = 3; ft = RB_FT_OUI;
            snprintf(match, sizeof(match), "%02x:%02x:%02x", b[0], b[1], b[2]);
        } else if (type == RB_FT_MAC && idLen == 12 && hexbytes(id, 6, b)) {
            lt = LINK_LF_MAC; bn = 6; ft = RB_FT_MAC;
            snprintf(match, sizeof(match), "%02x:%02x:%02x:%02x:%02x:%02x", b[0], b[1], b[2], b[3], b[4], b[5]);
        } else if (type == RB_FT_NAME && idLen >= 3 && idLen <= 32) {
            lt = LINK_LF_SSID; bn = idLen; ft = RB_FT_NAME;
            memcpy(b, id, idLen);
            snprintf(match, sizeof(match), "%.*s", idLen < 17 ? idLen : 17, id);
        } else {
            continue;
        }
        if (c->listCount >= MAX_REC || c->listLen + 2 + bn > sizeof(c->listBytes)) break;
        Rec &r = c->recs[c->listCount++];
        r.ft = ft;
        strlcpy(r.match, match, sizeof(r.match));
        snprintf(r.desc, sizeof(r.desc), "%.*s", dLen < 32 ? dLen : 32, desc);
        uint8_t *q = c->listBytes + c->listLen;
        q[0] = lt;
        q[1] = bn;
        memcpy(q + 2, b, bn);
        c->listCrc = crc32_upd(c->listCrc, q, 2 + bn);
        c->listLen += 2 + bn;
    }
}

static void send_list(Co *c)
{
    shell_link_send(LINK_T_SCAN, LINK_SCAN_LIST_BEGIN, LINK_LIST_FILTERS, nullptr, 0);
    uint16_t o = 0;
    while (o < c->listLen) {
        uint16_t end = o;
        while (end < c->listLen && end + 2 + c->listBytes[end + 1] - o <= LINK_PAYLOAD_MAX) end += 2 + c->listBytes[end + 1];
        if (end == o) break;
        shell_link_send(LINK_T_SCAN, LINK_SCAN_LIST_REC, LINK_LIST_FILTERS, c->listBytes + o, end - o);
        o = end;
    }
    uint8_t e[6] = { (uint8_t)c->listCount, (uint8_t)(c->listCount >> 8) };
    for (int i = 0; i < 4; ++i) e[2 + i] = (uint8_t)(c->listCrc >> (8 * i));
    shell_link_send(LINK_T_SCAN, LINK_SCAN_LIST_END, LINK_LIST_FILTERS, e, sizeof(e));
}

/* Keep the scanner on the role (and list) the running mode wants. */
static void sync_role(Co *c, uint32_t now)
{
    if (siggen_c5_sync(c->stRole, now)) {          /* SIGGEN keeps the C5 itself: its wish, no ROLE */
        c->role = LINK_ROLE_SIGGEN;
        return;
    }
    uint8_t role = desired_role();
    link_scan_role_t cfg;
    desired_cfg(role, &cfg);
    if (role == LINK_ROLE_DETECT && (now - c->listBuiltMs > 5000 || c->role != role)) {
        build_list(c);
        c->listBuiltMs = now;
    }
    bool cfgChanged = role != c->role || memcmp(&cfg, &c->cfg, sizeof(cfg));
    /* ...or its BLE scan is not running though asked for (a C5 restarted into the same role) */
    bool c5Differs = c->stNew || c->stRole != role || (role == LINK_ROLE_DETECT && c->stCrc != c->listCrc) ||
                     ((cfg.flags & LINK_SF_BLE) && rb_scan_c5_idle());
    if (!cfgChanged && !(c5Differs && now - c->roleSentMs > 3000)) return;
    if (role == LINK_ROLE_DETECT) send_list(c);
    shell_link_send(LINK_T_SCAN, LINK_SCAN_ROLE, role, (const uint8_t *)&cfg, sizeof(cfg));
    if (cfgChanged)
        Serial.printf("[C5] co-scan: role %s%s\n",
                      role == LINK_ROLE_DETECT ? "DETECT" : role == LINK_ROLE_PCAP ? "PCAP" : role == LINK_ROLE_RID ? "RID" : "SURVEY",
                      role == LINK_ROLE_DETECT ? (String(", ") + c->listCount + " records").c_str() : "");
    c->role = role;
    c->cfg = cfg;
    c->roleSentMs = now;
    c->stNew = false;
}

/* -------------------------------------------------------------- the C5's contest
 * The C5 runs the SDR (ESP-SDR) or the FPV receiver (C5VRX), one at a time: whichever was switched
 * on last has it, and the other is switched off. FPV is asked for by the Recon's FPV screen or the
 * phone's video (`fpv stream 1`); the SDR by its screen or the phone (`sdr on`). A C5USE line tells
 * the phone, which flips its own switch to match. The SDR's own WATCH (an FPV mark's picture) is the
 * SDR's: no contest while it runs. The Recon's FPV screen, opened before the phone took the SDR,
 * waits and gets the C5 back when the SDR ends. */
static void contest(uint32_t now)
{
    static bool s_fpvWas;
    static uint32_t s_fpvSince;
    const bool fpv = video_app_open() || fpv_stream_on();
    if (fpv && !s_fpvWas) s_fpvSince = ms_stamp(now);
    s_fpvWas = fpv;
    if (!fpv || !sdr_wanted() || sdr_watching()) return;
    if ((int32_t)(s_fpvSince - sdr_wanted_since()) >= 0) {       /* FPV came last: the SDR goes */
        sdr_yield();
        shell_toast("SDR OFF: FPV HAS THE C5", C_CYAN, 2000);
        Serial.println("C5USE {\"use\":\"fpv\",\"off\":\"sdr\"}");
    } else if (fpv_stream_on()) {                                   /* the SDR came last: the phone's video goes */
        fpv_stream_set(false);
        shell_toast("FPV OFF: THE SDR HAS THE C5", C_CYAN, 2000);
        Serial.println("C5USE {\"use\":\"sdr\",\"off\":\"fpv\"}");
    } else {                                                        /* the Recon's FPV screen: it waits */
        static uint32_t s_saidFor;
        if (s_saidFor != sdr_wanted_since()) {
            s_saidFor = sdr_wanted_since();
            shell_toast("FPV WAITS: THE SDR HAS THE C5", C_CYAN, 2500);
        }
    }
}

/* -------------------------------------------------------------- tick */
static void batt_service(uint32_t now);
static void on_bat(Co *c, const char *text, int len);

static void coscan_tick_c5(void);

/* Whose the C5 is, for FREEDRIVER to say (freedriver.h FDW_*): one that takes it from the scanner, or one that needs
 * all the scanner hears (a capture, a hunt). FDW_NONE: the scan's, which shares it with the checks. */
static uint8_t c5_user(void)
{
    if (c5OtaBusy()) return FDW_UPDATE;
    if (sdr_owns_c5()) return FDW_SDR;
    if (video_app_open() || fpv_stream_on()) return FDW_FPV;
    if (sdr_watching()) return FDW_SDR;
    bool phone;
    if (talk_has_c5(&phone)) return phone ? FDW_TALK_APP : FDW_TALK;
    if (siggen_c5_wanted()) return FDW_SIGGEN;
    const int i = ModeManager::activeIndex();
    if (rb_cap_on() || (i >= 0 && !strcmp(ModeManager::at(i).id, "pcap"))) return FDW_PCAP;
    return fox_hunt_on() ? FDW_FOX : FDW_NONE;
}

void coscan_tick(void)
{
    coscan_tick_c5();
    /* FREEDRIVER (freedriver.cpp): asks the scanner while it runs, says "noc5" while it does not */
    Co *c = sdr_owns_c5() ? nullptr : s_co;
    bool scan = c && !c5OtaBusy() && !c->want && running_kind(c, millis()) == K_SCAN;
    freedriver_tick(scan, c ? c->role : LINK_ROLE_IDLE, c5_user());
}

static void coscan_tick_c5(void)
{
    contest(millis());
    batt_service(millis());     /* the battery, whatever the C5 runs (held while it cannot say) */
    /* ESP-SDR is the C5's third role: while an SDR session holds the C5 (SDR tile, the phone's
     * SDR view, or getting the C5 back from it) nothing here talks to it (sdr_link.cpp) */
    const bool quickReturn = !video_app_open() && !fpv_stream_on() && !siggen_c5_wanted() &&
                             !c5OtaBusy() && !otaStaging() && !rb_cap_on() && !fox_hunt_on();
    sdr_tick(quickReturn);
    char bat[96];
    if (sdr_bat_take(bat, sizeof bat)) on_bat(s_co, bat, (int)strlen(bat));   /* the Recon's ESP-SDR: the C5's reading as ever */
    if (sdr_owns_c5()) return;
    Co *c = co();
    if (!c) return;
    uint32_t now = millis();
    sensors_screens_tick();             /* the small screens on the Grove port: what they show, about once a second */
    if (c->queryAt && (int32_t)(now - c->queryAt) >= 0) {
        c->queryAt = 0;
        c5OtaQuery();
    }
    /* A quiet link (the C5 idle, or an image that only answers): ask it what
     * it runs, so the shell's baud-rate follower always has traffic to judge
     * (silence means the wrong rate, shell.cpp). */
    static uint32_t s_pingMs;
    if (now - shell_last_good_ms > 3000 && now - s_pingMs > 4000 && !c5OtaBusy()) {
        s_pingMs = now;
        c5OtaQuery();
    }
    static uint32_t s_readMs;
    if (now - s_readMs >= 500) {
        s_readMs = now;
        read_status(c);
    }
    if (c5OtaBusy()) return;
    if (c5OtaManualBootAge() < 120000) {         /* a slot picked by hand (c5boot): no switching away... */
        /* ...but the scanner picked by hand (an update's last step, too) gets its role and flags at
         * once: without them it ran two minutes with no probe requests and its BLE scan paused */
        if (running_kind(c, now) == K_SCAN) sync_role(c, now);
        return;
    }

    /* An upload (console staging or the C5 relay) wins over video: the video
     * passthrough starved the upload's USB and the S3 restarted mid-way. */
    bool uploading = otaStaging() || c5OtaBusy();
    bool want = (video_app_open() || fpv_stream_on() || sdr_watching()) && !uploading;
    int kind = running_kind(c, now);
    if (want && kind == K_VRX) sdr_watch_tick(now);   /* the SDR's FPV watch: its channel */
    if (!c->wantInit || want != c->want) {
        c->wantInit = true;
        c->want = want;
        c->wantChangedMs = now;
        /* FPV closed: no more video over the link, at once */
        if (!want && kind == K_VRX) shell_link_command(LINK_CMD_IDLE, 1);
        if (want) shell_link_command(LINK_CMD_IDLE, 0);
        c->idleSentMs = now;
    }
    if (ms_ahead(c->holdUntil, now, HOLD_AHEAD_MAX)) {
        /* a switch under way: over once the image asked for is heard (C5VRX's INFO, the
         * scanner's STAT, or the new image's answer to a query), not after a fixed wait */
        if (c->bootKind == K_UNKNOWN || kind != c->bootKind || c5OtaBootPending() >= 0) return;
        Serial.printf("[C5] co-scan: the %s is up\n", kind == K_VRX ? "FPV receiver" : "scanner");
        c->holdUntil = now;
    }
    c->bootKind = K_UNKNOWN;

    if (want) {
        if (kind == K_SCAN && c->vrxSlot >= 0) boot_slot(c, c->vrxSlot, K_VRX, "FPV opened", now);
        else if (kind == K_SCAN && c->scanSlot >= 0 && c->statusAge < 90000) sdr_c5vrx_wanted();   /* ESP-SDR took its slot: from the card */
        else if (kind == K_VRX && !(shell_have_info && now - shell_info_ms < VIDEO_LIVE_MS) && now - c->idleSentMs > 300) {
            shell_link_command(LINK_CMD_IDLE, 0);
            c->idleSentMs = now;
        }
        return;
    }
    if (kind == K_VRX) {
        if (shell_have_info && now - shell_info_ms < VIDEO_LIVE_MS && now - c->idleSentMs > 2000) {
            shell_link_command(LINK_CMD_IDLE, 1);
            c->idleSentMs = now;
        }
        if ((!quickReturn || now - c->wantChangedMs > FPV_OFF_MS) && c->scanSlot >= 0) boot_slot(c, c->scanSlot, K_SCAN, "FPV closed", now);
        return;
    }
    if (kind == K_SCAN) sync_role(c, now);
}

void coscan_summary(char *value, size_t n, uint16_t *col)
{
    Co *c = co();
    uint32_t now = millis();
    int kind = c ? running_kind(c, now) : K_UNKNOWN;
    if (sdr_owns_c5()) {
        const sdr_phase_t p = sdr_c5_phase();
        snprintf(value, n, p == SDRP_RUN ? "SDR" : p == SDRP_USB ? "SDR USB" : "TO SDR");
        *col = p == SDRP_RUN || p == SDRP_USB ? C_ACCENT : C_YELLOW;
        return;
    }
    if (kind == K_SCAN && c->stRole >= 0) {
        bool zb = strstr(c->stat, "\"zbok\":1") != nullptr;
        if (c->stRole == LINK_ROLE_SIGGEN) {      /* the signal generator (app_siggen.cpp) */
            snprintf(value, n, "SIGGEN");
            *col = C_RED;
            return;
        }
        if (c->stRole == LINK_ROLE_RID) snprintf(value, n, "5G 2G RID");
        else if (c->stRole == LINK_ROLE_IDLE) snprintf(value, n, "IDLE");
        else snprintf(value, n, zb ? "2G 5G ZB" : "2G 5G");
        *col = C_ACCENT;
    } else if (kind == K_SCAN) {
        snprintf(value, n, "STARTING");
        *col = C_YELLOW;
    } else if (kind == K_VRX) {
        snprintf(value, n, c->want ? "FPV" : "TO SCAN");
        *col = c->want ? C_CYAN : C_YELLOW;
    } else {
        snprintf(value, n, "NO LINK");
        *col = C_DIM;
    }
}

static uint32_t s_wdframeMs = UINT32_MAX / 2;   /* last WDFRAME: a scanner that sends them needs no survey fallback */

/* ------------------------------------------------------------ battery */
/* The battery as the display shows it (batt_core.h): the S3's own reading of its BAT pad (GPIO10,
 * below, a pass every 125 ms whatever the C5 runs: a charger plugged in or pulled shows within a
 * second), every BAT line from the C5 (the scanner, C5VRX and the Recon's own ESP-SDR, every 2 s
 * and at once when its host comes or goes: its pad's reading and whether a USB host is on the C5's
 * USB-C; ESP-SDR's through sdr_link.cpp), the display's own USB host, and held while no C5 line can
 * come (an ESP-SDR that sends none has the C5, an update or a switch of images runs).
 * Whether a cell is fitted: bat [auto|fitted|none] (NVS "c5co"/"bat"); in auto a cell once seen is
 * remembered ("c5co"/"batl") until `bat auto` is given again. Each reading's trim from `bat cal`
 * ("c5co"/"bt3" and "bt5": parts in 10000). What each chip's reading says at the chargers' 4.2 V,
 * learned as a charge is full ("c5co"/"bt3t" and "bt5t", mV, and "btts": which were seen there, not
 * from a cell resting full; forgotten by `bat cal`): the scale the charge is read on (batt_core.h).
 * What the loads take off each reading on the battery, learned at a pull from full ("c5co"/"btl3"
 * and "btl5", mV; forgotten by `bat cal` too): added back, so full stays full off the charger.
 * `bat log`: its last changes, when and why. On USB
 * power, what it says (the charge shown, the top and its minutes) is kept where a restart of the
 * display (an update by USB or over the air, a crash, a watchdog, a mode that restarts it) leaves
 * it, and taken back after one (batt_resume): no charger shows by a step then, and at the top the
 * reading less the chargers' whole lift is no charge (99 % came back as 90). */
static batt_t s_batt;
static bool s_battOn;
static uint16_t s_trim3 = 10000, s_trim5 = 10000;   /* the S3's and the C5's readings x this / 10000 */
static int s_raw3, s_raw5;                          /* the last readings untrimmed, for bat cal */
static uint32_t s_raw3Ms, s_raw5Ms;
static int32_t s_raw3Sum;                           /* the S3's passes untrimmed, BATT_PASS_N to a reading */
static int s_raw3N;

static uint16_t trim_ok(uint16_t t) { return t >= 9200 && t <= 10800 ? t : 10000; }

/* RTC memory, which a restart leaves as it was; a power-on's leftovers fail the sum (so do an
 * image's whose keep was laid out otherwise). */
RTC_NOINIT_ATTR static batt_keep_t s_keep;
RTC_NOINIT_ATTR static uint32_t s_keepSum;
static int s_bootRaw;                               /* this start: the ROM's reset reason ... */
static int s_bootPct = -1;                          /* ... the charge kept across it (-1: nothing kept) */
static uint32_t s_bootTop;                          /* ... and how long it was at the top then, ms */

static uint32_t keep_sum(const batt_keep_t *k)
{
    const uint8_t *p = (const uint8_t *)k;
    uint32_t h = 0x6b617462u ^ (uint32_t)BATT_KEEP_VER * 0x9e3779b9u;
    for (size_t i = 0; i < sizeof(*k); ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

static batt_t *batt(void)
{
    if (!s_battOn) {
        int m = BATT_AUTO, t3 = 0, t5 = 0, ts = 0, l3 = 0, l5 = 0;
        bool l = false;
        Preferences p;
        if (p.begin("c5co", true)) {
            m = p.getUChar("bat", BATT_AUTO);
            l = p.getBool("batl", false);
            s_trim3 = trim_ok(p.getUShort("bt3", 10000));
            s_trim5 = trim_ok(p.getUShort("bt5", 10000));
            t3 = p.getUShort("bt3t", 0);
            t5 = p.getUShort("bt5t", 0);
            ts = p.getUChar("btts", 0);
            l3 = p.getUChar("btl3", 0);
            l5 = p.getUChar("btl5", 0);
            p.end();
        }
        batt_init(&s_batt, m < BATT_MODES ? m : BATT_AUTO, l);
        batt_set_top(&s_batt, t3, t5, ts);
        batt_set_load(&s_batt, l3, l5);
        /* restarts that leave RTC memory as it was: the software's, a panic's, the watchdogs', and the
         * display's USB resetting the digital core (an update by USB: this IDF says "unknown" for it) */
        const esp_reset_reason_t r = esp_reset_reason();
        const soc_reset_reason_t raw = esp_rom_get_reset_reason(0);
        const bool warm = r == ESP_RST_SW || r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT ||
                          r == ESP_RST_WDT || raw == RESET_REASON_CORE_USB_UART || raw == RESET_REASON_CORE_USB_JTAG;
        s_bootRaw = (int)raw;
        if (warm && s_keepSum == keep_sum(&s_keep)) {
            batt_resume(&s_batt, &s_keep);
            if (s_batt.resume.why) {
                s_bootPct = s_batt.resume.pctf >= 0.0f ? (int)(s_batt.resume.pctf + 0.5f) : 0;
                s_bootTop = s_batt.resume.top_ms;
            }
        }
        s_keepSum = 0;
        s_battOn = true;
    }
    return &s_batt;
}

static void batt_save(void)
{
    Preferences p;
    if (!p.begin("c5co", false)) return;
    p.putUChar("bat", s_batt.mode);
    p.putBool("batl", s_batt.learned);
    p.end();
}

static void trims_save(void)
{
    Preferences p;
    if (!p.begin("c5co", false)) return;
    p.putUShort("bt3", s_trim3);
    p.putUShort("bt5", s_trim5);
    p.end();
}

static void tops_save(void)
{
    Preferences p;
    if (!p.begin("c5co", false)) return;
    p.putUShort("bt3t", s_batt.top3);
    p.putUShort("bt5t", s_batt.top5);
    p.putUChar("btts", s_batt.top_sure);
    p.end();
}

static void loads_save(void)
{
    Preferences p;
    if (!p.begin("c5co", false)) return;
    p.putUChar("btl3", s_batt.load3);
    p.putUChar("btl5", s_batt.load5);
    p.end();
}

/* A trim given by hand puts the readings on another scale: the tops and the loads' shares learned on
 * the old one go (each is learned again at the next full, and the next pull from it). */
static void tops_forget(batt_t *b)
{
    if (b->top3 || b->top5) {
        batt_set_top(b, 0, 0, 0);
        tops_save();
    }
    if (b->load3 || b->load5) {
        batt_set_load(b, 0, 0);
        loads_save();
    }
}

/* The S3's own reading of the cell: GPIO10 (ADC1 channel 9), the display board's divider on the
 * S3's BAT pad (Seeed's schematic: R14 316K over R15 160K, 0.336 of the cell, 1.41 V at 4.2 V),
 * at 6 dB (to about 1.75 V), converted with the chip's own calibration (eFuse). A pass every 125 ms
 * (batt_pass_s3, which makes the readings of them and judges a plug or a pull at once): 65
 * conversions, the first dropped (a 106K source and the sampling capacitor), the middle 40 of the
 * other 64 averaged (a radio burst's dip in a few of them left out), its spread the range of that
 * middle; loaded while the motor runs (its draw on the cell is no level). About 2 ms: a charging
 * board's conversions spread 136-163 mV (at the cell), and a pass of 40 of them scatters half as
 * much as one of 10, so a step stands out of it twice as soon. A pin under 0.5 V has no divider on
 * it (a display without one): nothing is sent, and the C5's reading is the cell's. */
#define S3BAT_CONV 64                               /* conversions kept a pass */
#define S3BAT_NUM 476                               /* (316 + 160) / 160 */
#define S3BAT_DEN 160
static esp_adc_cal_characteristics_t s_adcCal;
static int8_t s_adcOn = -1;                         /* -1 not tried, 0 failed, 1 on */

static void s3bat_pass(batt_t *b, uint32_t now)
{
    if (s_adcOn < 0) {
        s_adcOn = adc1_config_width(ADC_WIDTH_BIT_12) == ESP_OK && adc1_config_channel_atten(ADC1_CHANNEL_9, ADC_ATTEN_DB_6) == ESP_OK;
        if (s_adcOn) esp_adc_cal_characterize(ADC_UNIT_1, ADC_ATTEN_DB_6, ADC_WIDTH_BIT_12, 1100, &s_adcCal);
    }
    if (s_adcOn != 1) return;
    int r[S3BAT_CONV], n = 0;
    for (int i = 0; i <= S3BAT_CONV; ++i) {
        int x = adc1_get_raw(ADC1_CHANNEL_9);
        if (i == 0 || x < 0) continue;
        int k = n++;
        for (; k > 0 && r[k - 1] > x; --k) r[k] = r[k - 1];   /* kept in order */
        r[k] = x;
    }
    if (n < 8) return;
    int t = n * 3 / 16, sum = 0;                    /* 64: the middle 40 */
    for (int i = t; i < n - t; ++i) sum += r[i];
    uint32_t raw = (uint32_t)(sum / (n - 2 * t));
    int sp = r[n - t - 1] - r[t];
    int pin = (int)esp_adc_cal_raw_to_voltage(raw, &s_adcCal);
    if (pin < 500) return;
    int pinSp = (int)esp_adc_cal_raw_to_voltage(raw + (uint32_t)sp > 4095 ? 4095 : raw + (uint32_t)sp, &s_adcCal) - pin;
    int cell = pin * S3BAT_NUM / S3BAT_DEN;
    s_raw3Sum += cell;
    if (++s_raw3N >= BATT_PASS_N) {
        s_raw3 = (int)(s_raw3Sum / s_raw3N);
        s_raw3Ms = ms_stamp(now);
        s_raw3Sum = 0;
        s_raw3N = 0;
    }
    batt_pass_s3(b, now, (int)((int32_t)cell * s_trim3 / 10000), pinSp * S3BAT_NUM / S3BAT_DEN,
                 haptic_busy() || haptic_holding());
}

static void batt_service(uint32_t now)
{
    static uint32_t s_ms;
    static bool s_plugged;
    /* the display's USB host: its start-of-frame packets (every 1 ms) stop the moment the cable
     * comes out, and come the moment it goes in: told every pass of the loop, not the next 125 ms */
    bool plugged = HWCDC::isPlugged();
    if (plugged != s_plugged) {
        s_plugged = plugged;
        if (s_ms) batt_tick(batt(), now, plugged, batt()->held);
    }
    if (now - s_ms < BATT_PASS_MS) return;
    s_ms = now;
    batt_t *b = batt();
    const Co *c = s_co;
    /* ESP-SDR has the C5: held, unless it is the Recon's own, which sends BAT lines as the others do */
    const bool sdrBat = sdr_bat_live();
    bool hold = (!sdrBat && (sdr_owns_c5() || shell_link_diverted())) || c5OtaBusy() || c5OtaBootPending() >= 0 ||
                (c && ms_ahead(c->holdUntil, now, HOLD_AHEAD_MAX));
    /* the S3's own loads (the FPV picture, its stream to the phone, SDR, frames coming in, the
     * screen's backlight): one starting or stopping is no charger to the meter (PTT and SIGGEN's
     * transmitter tell it too) */
    uint8_t load = (video_app_open() ? 1u : 0u) | (fpv_stream_on() ? 2u : 0u) | (sdr_watching() ? 4u : 0u) |
                   (shell_last_frame_ms && now - shell_last_frame_ms < 2000u ? 8u : 0u) | (shell_screen_on() ? 0u : 16u);
    batt_loads(b, now, load);   /* a change: as batt_quiet, and on the battery its step taken (the charge does not move with it) */
    batt_tick(b, now, plugged, hold);
    s3bat_pass(b, now);
    batt_keep(b, now, &s_keep);
    s_keepSum = keep_sum(&s_keep);
    if (b->learned_now) {
        b->learned_now = false;
        batt_save();
        Serial.printf("[BAT] a cell: %d mV, remembered (bat auto forgets it)\n", b->mv);
    }
    if (b->top_now) {
        b->top_now = false;
        tops_save();
        Serial.printf("[BAT] full: the chargers' 4.2 V reads %d mV on the s3 (%s), %d on the c5 (%s; 0: not yet), remembered\n",
                      b->top3, b->top_sure & 1 ? "seen there" : "from a cell resting full", b->top5,
                      b->top_sure & 2 ? "seen there" : "from a cell resting full");
    }
    if (b->load_now) {
        b->load_now = false;
        loads_save();
        Serial.printf("[BAT] pulled at full: the loads take %d mV off the s3's reading on the battery, %d off the c5's "
                      "(0: not yet), remembered\n", b->load3, b->load5);
    }
}

const batt_t *coscan_batt(void) { return batt(); }

void coscan_batt_quiet(void) { batt_quiet(batt(), millis()); }

bool coscan_battery(int *mv, int *pct)
{
    const batt_t *b = batt();
    if (b->state != BATT_DISCHARGING && b->state != BATT_CHARGING && b->state != BATT_FULL) return false;
    *mv = b->mv;
    *pct = b->pct < 0 ? 0 : b->pct;
    return true;
}

bool coscan_battery_charging(void)
{
    const batt_t *b = batt();
    return b->state == BATT_CHARGING || b->state == BATT_FULL;
}

/* bat log: what the meter said, oldest first, when and why (the step that said it and how long it
 * took from its first pass), and the passes' levels now. */
static void bat_log_print(const batt_t *b, uint32_t now)
{
    int n = batt_log_n(b);
    Serial.printf("OK bat log: %d change%s, oldest first; up %lu.%lu s\n", n, n == 1 ? "" : "s", (unsigned long)(now / 1000),
                  (unsigned long)(now / 100 % 10));
    for (int i = 0; i < n; ++i) {
        const batt_ev_t *e = batt_log_get(b, i);
        uint32_t ago = now - e->ms;
        char what[24], step[40] = "";
        bool cell = e->state == BATT_DISCHARGING || e->state == BATT_CHARGING || e->state == BATT_FULL;
        if (cell && e->pct >= 0) snprintf(what, sizeof what, "%s %d %%", batt_state_name((batt_state_t)e->state), e->pct);
        else snprintf(what, sizeof what, "%s", batt_state_name((batt_state_t)e->state));
        if (e->step && e->took) snprintf(step, sizeof step, ", %+d mV in %u.%u s", e->step, e->took / 1000u, e->took / 100u % 10u);
        else if (e->step) snprintf(step, sizeof step, ", %+d mV", e->step);
        else if (e->took) snprintf(step, sizeof step, ", in %u.%u s", e->took / 1000u, e->took / 100u % 10u);
        Serial.printf("  %lu.%lu s (%lu.%lu s ago) %s%s%s%s, %d mV; usb host: %s\n", (unsigned long)(e->ms / 1000),
                      (unsigned long)(e->ms / 100 % 10), (unsigned long)(ago / 1000), (unsigned long)(ago / 100 % 10), what,
                      e->why ? ": " : "", e->why ? batt_ext_name(e->why) : "", step, e->mv,
                      e->hosts == 3 ? "display and c5" : e->hosts == 1 ? "display" : e->hosts == 2 ? "c5" : "none");
    }
    int lvl, base, ceil, sg, weak, fast;
    bool live = batt_fast(b, now, &lvl, &base, &ceil);
    batt_marks(b, &sg, &weak, &fast);
    Serial.printf("  passes: %s; now %d mV, before %d mV, highest of late %d mV\n", live ? "judging" : "not judging", lvl,
                  base, ceil);
    Serial.printf("  passes' scatter about %d mV: a step of %d mV held, or %d mV at once\n", sg, weak, fast);
}

bool coscan_console(const String &verb, const String &rest)
{
    if (verb == "cpzair" && (rest=="on" || rest=="off")) {
        extern void cardputerAir(bool);
        cardputerAir(rest=="on");
        return true;
    }
    if (verb == "plutomesh") {
        extern void plutoShare(const String &);
        plutoShare(rest);
        return true;
    }
    if (verb == "plutoview") {
        extern void phone_spectrum_line(const String &);
        phone_spectrum_line(rest);
        return true;
    }
    if (verb == "cell") {
        extern void cell_console(const String &);
        cell_console(rest);
        return true;
    }
    if (verb == "sdr") return sdr_console(rest);   /* ESP-SDR on the C5 (sdr_link.cpp) */
    if (verb != "bat") return false;
    batt_t *b = batt();
    uint32_t now = millis();
    if (rest == "log") {
        bat_log_print(b, now);
        return true;
    }
    if (rest == "auto" || rest == "fitted" || rest == "none") {
        batt_set_mode(b, rest == "auto" ? BATT_AUTO : rest == "fitted" ? BATT_FITTED : BATT_NONE);
        batt_save();
    } else if (rest == "cal off") {
        s_trim3 = s_trim5 = 10000;
        trims_save();
        tops_forget(b);
    } else if (rest.startsWith("cal ")) {
        /* the cell's voltage on a meter (SW1 on, on the battery): each reading heard in the last 5 s
         * trimmed to it, 8 % at most (more is no trim: a wrong number, or a reading that is no cell's) */
        int want = rest.substring(4).toInt();
        if (want < 3000 || want > 4400) {
            Serial.println("ERR usage: bat cal <the cell's mV on a meter, 3000-4400>|off");
            return true;
        }
        bool any = false;
        for (int k = 0; k < 2; ++k) {
            int raw = k ? s_raw5 : s_raw3;
            uint32_t ms = k ? s_raw5Ms : s_raw3Ms;
            if (!raw || !ms || now - ms > 5000) continue;
            int32_t t = (int32_t)want * 10000 / raw;
            if (t < 9200 || t > 10800) {
                Serial.printf("[BAT] %s reads %d mV, %d.%d %% from %d: not trimmed\n", k ? "c5" : "s3", raw,
                              (int)((t > 10000 ? t - 10000 : 10000 - t) / 100), (int)((t > 10000 ? t - 10000 : 10000 - t) / 10 % 10), want);
                continue;
            }
            (k ? s_trim5 : s_trim3) = (uint16_t)t;
            any = true;
        }
        if (!any) {
            Serial.println("ERR bat cal: no reading in the last 5 s to trim");
            return true;
        }
        trims_save();
        tops_forget(b);
    } else if (rest.length()) {
        Serial.println("ERR usage: bat [auto|fitted|none|log|cal <mV>|cal off]");
        return true;
    }
    char what[48];
    if (b->state == BATT_DISCHARGING || b->state == BATT_CHARGING || b->state == BATT_FULL)
        snprintf(what, sizeof what, "%s %d %%, %d mV", batt_state_name(b->state), b->pct < 0 ? 0 : b->pct, b->mv);
    else if (b->state == BATT_NO_CELL)
        snprintf(what, sizeof what, "on usb, %s", b->learned || b->mode == BATT_FITTED ? "the cell not readable (switch off?)" : "no cell to read");
    else
        snprintf(what, sizeof what, "not known");
    /* each chip's reading as it came, and on the cell's scale (its top learned: what it reads at the
     * chargers' 4.2 V is 4200 there; not learned yet, as it came) */
    char src[2][80];
    for (int k = 0; k < 2; ++k) {
        const batt_src_t *x = k ? &b->c5 : &b->s3;
        int t = k ? b->top5 : b->top3;
        if (!x->ms) snprintf(src[k], sizeof src[k], "%s never", k ? "c5" : "s3");
        else if (t) snprintf(src[k], sizeof src[k], "%s %d mV, %d on the cell's scale (spread %d, %lu s ago)", k ? "c5" : "s3", x->mv,
                             (int)((int32_t)x->mv * BATT_TOP_TRUE_MV / t), x->spread, (unsigned long)((now - x->ms) / 1000));
        else snprintf(src[k], sizeof src[k], "%s %d mV, its scale not learned (spread %d, %lu s ago)", k ? "c5" : "s3", x->mv,
                      x->spread, (unsigned long)((now - x->ms) / 1000));
    }
    int lvl, base, ceil;
    bool live = batt_fast(b, now, &lvl, &base, &ceil);
    /* the scale and the top: what each reads at the chargers' 4.2 V, the cell's own as read, and on
     * USB how long it has been held at the top (full at BATT_FULL_MS) */
    char tops[96], level[48], top[72];
    char t3[32] = "not yet", t5[32] = "not yet";
    if (b->top3) snprintf(t3, sizeof t3, "%u mV (%s)", (unsigned)b->top3, b->top_sure & 1 ? "seen" : "from rest");
    if (b->top5) snprintf(t5, sizeof t5, "%u mV (%s)", (unsigned)b->top5, b->top_sure & 2 ? "seen" : "from rest");
    snprintf(tops, sizeof tops, "4.2 V reads: s3 %s, c5 %s", t3, t5);
    /* the loads' share of each reading on the battery (learned at a pull from full), and the told
     * loads' step now */
    char loads[112];
    snprintf(loads, sizeof loads, "the loads take off on the battery: s3 %d mV (%s), c5 %d mV (%s); told loads %+d mV",
             b->load3 ? b->load3 : BATT_LOAD_MV, b->load3 ? "learned" : "not yet", b->load5 ? b->load5 : BATT_LOAD_MV,
             b->load5 ? "learned" : "not yet", b->ls_mv);
    level[0] = 0;
    if ((b->state == BATT_DISCHARGING || b->state == BATT_CHARGING || b->state == BATT_FULL) && b->ocv_mv > 0)
        snprintf(level, sizeof level, "; the cell about %d mV at rest", b->ocv_mv);
    top[0] = 0;
    if (b->state == BATT_CHARGING && (b->full_since || b->cv_soft))   /* (from the knee, when CV began) */
        snprintf(top, sizeof top, "; at the top %lu min, full at %lu",
                 (unsigned long)((now - (b->full_since ? b->full_since : b->cv_soft)) / 60000UL), (unsigned long)(BATT_FULL_MS / 60000UL));
    else if (b->state == BATT_CHARGING)
        snprintf(top, sizeof top, "; at the top: not yet (%u minutes kept)", (unsigned)b->cvm_n);
    else if (b->state == BATT_FULL && b->ext && b->full_since)
        snprintf(top, sizeof top, "; the chargers %s, %lu min from the top", b->chg_done ? "finished" : "still topping it off",
                 (unsigned long)((now - b->full_since) / 60000UL));
    /* this start: why the display restarted, and what it took back (batt_resume) */
    char boot[112];
    if (s_bootPct >= 0)
        snprintf(boot, sizeof boot, "reset 0x%x, kept from before it: %d %%, %lu min at the top", s_bootRaw, s_bootPct,
                 (unsigned long)(s_bootTop / 60000UL));
    else
        snprintf(boot, sizeof boot, "reset 0x%x, nothing kept (on the battery then, a power-on, or a new image's first start)", s_bootRaw);
    Serial.printf("OK bat %s: %s%s%s; %s; %s, %s, using %s%s; usb host: display %s, c5 %s; cell %s; trim by hand s3 %u c5 %u; %s; "
                  "%s; plug and pull %s; this start: %s\n",
                  batt_mode_name(b->mode), what, level, top, b->ext ? batt_ext_name(b->ext_why) : "no usb power seen", src[0], src[1],
                  b->src ? batt_src_name(b->src) : "neither", b->s3_off ? " (s3 disagrees with the c5)" : "",
                  b->host_s3 ? "yes" : "no", b->host_c5 ? "yes" : "no",
                  b->mode == BATT_FITTED ? "fitted (set)" : b->mode == BATT_NONE ? "none (set)" : b->learned ? "seen on this unit" : "not seen yet",
                  (unsigned)s_trim3, (unsigned)s_trim5, tops, loads, live ? "judged at once" : "judged from the readings", boot);
    return true;
}

static void on_bat(Co *c, const char *text, int len)
{
    JsonDocument doc;
    if (deserializeJson(doc, text, len)) return;
    int mv = doc["mv"] | 0;
    int spread = (doc["max"] | 0) - (doc["min"] | 0);
    int usb = doc["usb"].is<int>() ? (int)doc["usb"] : -1;     /* an older C5 image sends none */
    bool chg = (doc["chg"] | 0) != 0;                           /* sent at once as its host came or went */
    if (c && !strcmp(doc["src"] | "", "vrx")) c->vrxMs = millis();
    s_raw5 = mv;
    s_raw5Ms = ms_stamp(millis());
    batt_t *b = batt();
    batt_reading(b, millis(), (int)((int32_t)mv * s_trim5 / 10000), spread, usb, chg);
    static uint32_t s_print;
    if (!s_print || millis() - s_print > 60000) {
        s_print = ms_stamp(millis());
        Serial.printf("C5BAT {\"mv\":%d,\"spread\":%d,\"usb\":%d,\"state\":\"%s\",\"pct\":%d}\n", mv, spread, usb,
                      batt_state_name(b->state), b->pct);
    }
}

int coscan_c5_image(void)
{
    if (sdr_owns_c5()) return COSCAN_IMG_SDR;
    Co *c = s_co;
    if (!c) return COSCAN_IMG_UNKNOWN;
    int k = running_kind(c, millis());
    return k == K_SCAN ? COSCAN_IMG_SCAN : k == K_VRX ? COSCAN_IMG_VRX : COSCAN_IMG_UNKNOWN;
}

/* ------------------------------------------------------------- lines */
static void on_stat(Co *c, const char *text, int len)
{
    c->scanMs = millis();
    JsonDocument doc;
    if (deserializeJson(doc, text, len)) return;
    c->stRole = doc["role"] | -1;
    c->stCrc = strtoul(doc["lcrc"] | "0", nullptr, 16);
    /* its uptime went back: it restarted (a c5boot by hand, an update, a reset) into the same role
     * with none of the flags it was sent (probe requests, BLE): they go again (the role alone
     * would not say so) */
    uint32_t up = doc["up"] | 0;
    if (up < c->stUp) c->stNew = true;
    c->stUp = up;
    int bon = doc["bon"] | -1;                      /* 1 scans BLE for us, 0 can, -1 / absent cannot */
    rb_scan_c5_stat(bon >= 0, bon == 1);
    freedriver_c5(doc["net"].is<int>());              /* absent: an older scanner, without FREEDRIVER */
    int n = len < LINK_PAYLOAD_MAX ? len : LINK_PAYLOAD_MAX;
    memcpy(c->stat, text, n);
    c->stat[n] = 0;
    if (!c->statPrintMs || c->scanMs - c->statPrintMs >= 10000) {
        c->statPrintMs = c->scanMs;
        Serial.printf("C5SCAN %s\n", c->stat);
    }
}

static bool alert_due(Co *c, const char *mac)
{
    uint32_t now = millis();
    int slot = -1, oldest = 0;
    for (int i = 0; i < 32; ++i) {
        if (!strcmp(c->alerted[i].mac, mac)) { slot = i; break; }
        if (c->alerted[i].ms < c->alerted[oldest].ms) oldest = i;
    }
    if (slot >= 0) {
        bool due = now - c->alerted[slot].ms > 60000;
        c->alerted[slot].ms = now;
        return due;
    }
    strlcpy(c->alerted[oldest].mac, mac, sizeof(c->alerted[oldest].mac));
    c->alerted[oldest].ms = now;
    return true;
}

static const char *band_tag(const char *band)
{
    return !strcmp(band, "5g") ? "5G" : !strcmp(band, "154") ? "ZB" : "2G";
}

static void on_hit(Co *c, const char *text, int len)
{
    JsonDocument doc;
    if (deserializeJson(doc, text, len)) return;
    int fi = doc["fi"] | -1;
    const char *mac = doc["mac"] | "";
    const char *band = doc["band"] | "2g";
    const char *kind = doc["kind"] | "";
    const char *ssid = doc["ssid"] | "";
    int rssi = doc["rssi"] | 0;
    if (fi < 0 || fi >= c->listCount || !mac[0]) return;
    const Rec &r = c->recs[fi];
    uint8_t ft = r.ft;
    char match[18];
    strlcpy(match, r.match, sizeof(match));
    if (ft == RB_FT_NAME) {                         /* a name filter on an SSID */
        ft = !strcmp(kind, "probe") ? RB_FT_PROBE : RB_FT_BEACON;
        strlcpy(match, ssid, sizeof(match));
    }
    char desc[40];
    snprintf(desc, sizeof(desc), "%.32s %s", r.desc[0] ? r.desc : "C5", band_tag(band));
    rb_detection(mac, match, desc, rssi, ft, true);
    if (alert_due(c, mac)) {
        char t[48];
        snprintf(t, sizeof(t), "%s HIT %.24s", band_tag(band), r.desc[0] ? r.desc : mac);
        shell_toast(t, C_RED, 2500);              /* a hit: the alert's red */
        shell_beep(3600, 80);                     /* by the piezo's 4 kHz, a step under a detection's own */
    }
}

static void on_frame(Co *c, const uint8_t *p, int len, bool wd)
{
    if (len < (int)sizeof(link_frame_hdr_t) || (!wd && !pcap_c5_frame && !rb_cap_on())) return;
    link_frame_hdr_t h;
    memcpy(&h, p, sizeof(h));
    const uint8_t *d = p + sizeof(h);
    int n = len - (int)sizeof(h);
    /* cap 0: a header with no frame, which went on as a zero-length frame whose type was
     * read from the last frame's first byte */
    if (!h.cap || h.cap > FRAME_MAX || h.off + n > h.cap) return;
    if (h.off == 0) {
        c->fon = true;
        c->fid = h.id;
        c->fcap = h.cap;
        c->fgot = 0;
        c->fh = h;
    }
    if (!c->fon || h.id != c->fid || h.off != c->fgot) {
        c->fon = false;                              /* a piece went missing */
        return;
    }
    memcpy(c->frame + h.off, d, n);
    c->fgot += n;
    if (c->fgot < c->fcap) return;
    c->fon = false;
    if (wd) wdWifiFrame(c->frame, c->fcap, (uint8_t)(c->frame[0] >> 4), c->fh.rssi, c->fh.ch);
    else {
        rb_cap_frame(c->fh.phy, c->fh.ch, c->fh.rssi, c->fh.rate, c->frame, c->fcap);
        if (pcap_c5_frame) pcap_c5_frame(c->fh.phy, c->fh.ch, c->fh.rssi, c->fh.rate, c->frame, c->fcap);
        fox_hunt_c5_frame(c->fh.phy, c->fh.ch, c->fh.rssi, c->frame, c->fcap);   /* FOXHUNTER's target */
    }
}

/* ------------------------------------------------------------ probe requests */
/* Every probe request the scanner hears goes to the phone's probe lists (PCAP > Probes, the
 * wardrive's live probes) through the one gate (probe_gate.h, rb_capture.cpp rb_probe_offer: a
 * device's first ask for a network at once, the same ask once a minute, never past the Bluetooth
 * link's room), as a PROBE line:
 *   PROBE {"mac":"AA:BB:CC:DD:EE:FF","rssi":-60,"ch":6,"band":"2g"[,"ssid":".."]}
 * A scanner that sends PROBE packets (link_proto.h) has them in every role, every network a
 * device asks for; an older one only names a device in its survey (DEV lines, the first network
 * heard, once a minute), and those go through the gate instead. While a capture takes the band,
 * its PKT lines carry them (rb_capture.cpp). */
#define PROBE_ON_MS 6500u       /* the scanner said within this that it sends them (it says so every 2 s) */

static bool cap_has(uint8_t ch) { return rb_cap_on() && (rb_cap_cfg().radios & (ch > 14 ? 2 : 1)); }

static bool c5_sends_probes(const Co *c) { return c->prMs && millis() - c->prMs < PROBE_ON_MS; }

static void on_probe(Co *c, const uint8_t *p, int len)
{
    c->prMs = ms_stamp(millis());
    link_probe_t h;
    const uint8_t *ss;
    size_t n;
    if (!pr_unpack(p, (size_t)len, &h, &ss, &n) || cap_has(h.ch)) return;   /* LINK_PROBE_ON alone, or the capture's */
    c->prIn++;
    if (rb_probe_offer(h.sa, ss, n, h.rssi, h.ch)) c->prSent++;
    fox_probe_heard(h.sa, ss, n, h.rssi, h.ch, true);   /* FOXHUNTER's probe hunt: held 2 s a device by the C5 */
}

/* "aa:bb:cc:dd:ee:ff" as its six bytes. */
static bool mac_bytes(const char *s, uint8_t out[6])
{
    if (strlen(s) != 17) return false;
    for (int i = 0; i < 6; ++i) {
        uint8_t h = hexnib(s[3 * i]), l = hexnib(s[3 * i + 1]);
        if (h > 15 || l > 15 || (i < 5 && s[3 * i + 2] != ':')) return false;
        out[i] = (uint8_t)(h << 4 | l);
    }
    return true;
}

/* An older scanner's survey line for a probe request (DEV, "kind":"probe"): through the gate. */
static void probe_from_dev(Co *c, const char *text, int len)
{
    JsonDocument doc;
    if (deserializeJson(doc, text, len)) return;
    uint8_t sa[6];
    if (!mac_bytes(doc["mac"] | "", sa)) return;
    uint8_t ch = (uint8_t)(doc["ch"] | 0);
    if (cap_has(ch)) return;
    const char *ssid = doc["ssid"] | "";
    size_t n = strlen(ssid);
    if (n > 32) n = 32;
    int8_t rssi = (int8_t)(doc["rssi"] | 0);
    c->prIn++;
    if (rb_probe_offer(sa, (const uint8_t *)ssid, n, rssi, ch)) c->prSent++;
    fox_probe_heard(sa, (const uint8_t *)ssid, n, rssi, ch, true);   /* a probe hunt: a device a minute at most */
}

void coscan_probe_note(char *o, size_t n)
{
    const Co *c = s_co;
    if (!c) {
        snprintf(o, n, " c5 none");
        return;
    }
    snprintf(o, n, " c5 %s in %lu went %lu", c5_sends_probes(c) ? "every-role" : "survey-only", (unsigned long)c->prIn,
             (unsigned long)c->prSent);
}

void coscan_line(uint8_t kind, const char *text, int len)
{
    Co *c = co();
    if (!c || len <= 0) return;
    switch (kind) {
    case LINK_LINE_STAT: on_stat(c, text, len); siggen_c5_line(kind, text, len); break;
    case LINK_LINE_SIGGEN: c->scanMs = millis(); siggen_c5_line(kind, text, len); break;
    case LINK_LINE_HIT: c->scanMs = millis(); on_hit(c, text, len); break;
    case LINK_LINE_FRAME: c->scanMs = millis(); on_frame(c, (const uint8_t *)text, len, false); break;
    case LINK_LINE_WDFRAME: c->scanMs = s_wdframeMs = millis(); on_frame(c, (const uint8_t *)text, len, true); break;
    case LINK_LINE_BLE: c->scanMs = millis(); rb_scan_c5_reports((const uint8_t *)text, len); break;
    case LINK_LINE_SENSOR: c->scanMs = millis(); sensors_line(text, len); break;   /* the Grove port's unit */
    case LINK_LINE_GROVE_TEXT:
        c->scanMs = millis();
        if (len >= 4 && !memcmp(text,"UCPZ",4)) {
            extern void ui_grove_key(const char *,int);
            if (sensors_uart() && !sensors_mesh()) ui_grove_key(text,len);
        } else sensors_text(text,len);
        break;   /* ... a line its serial unit sent */
    case LINK_LINE_THERMAL: c->scanMs = millis(); sensors_thermal((const uint8_t *)text, len); break;   /* its thermal camera */
    case LINK_LINE_PROBE: c->scanMs = millis(); on_probe(c, (const uint8_t *)text, len); break;
    case LINK_LINE_NETSEEN:                       /* FREEDRIVER: an open network heard, a check's result, the check's state */
    case LINK_LINE_NETRES:
    case LINK_LINE_NETST: c->scanMs = millis(); freedriver_line(kind, text, len); break;
    case LINK_LINE_DEV:
        fox_hunt_c5_dev(text, len);                 /* FOXHUNTER's list: Wi-Fi and 802.15.4 devices */
        if (memmem(text, (size_t)len, "\"kind\":\"probe\"", 14)) {
            sdlog_probe(text, len);                 /* probes.csv */
            /* an older scanner: its survey's probe requests are all the phone gets, through the
             * gate (before the USB copy below, so the app on USB has the PROBE line first) */
            if (!c5_sends_probes(c)) probe_from_dev(c, text, len);
        }
        if (wdOn()) {                               /* wardriving: 802.15.4 devices as WD lines */
            JsonDocument doc;
            if (deserializeJson(doc, text, len)) break;
            /* survey beacon lines only from a scanner that sends no WDFRAME: they
             * carry no security or IEs, and would win the first sighting */
            if (!strcmp(doc["t"] | "", "wifi") && !strcmp(doc["kind"] | "", "beacon") && millis() - s_wdframeMs > 30000)
                wdWifiSeen(doc["mac"] | "", doc["ssid"] | "", (uint8_t)(doc["ch"] | 0), (int8_t)(doc["rssi"] | 0));
            if (!strcmp(doc["t"] | "", "154"))
                wd154(doc["mac"] | "", doc["eui"] | "", (int8_t)(doc["rssi"] | 0), (uint8_t)(doc["ch"] | 0),
                      (uint16_t)strtoul(doc["pan"] | "FFFF", nullptr, 16), (uint8_t)(doc["lqi"] | 0));
            if (desired_role() != LINK_ROLE_SURVEY) break;
        }
        /* the raw survey, a line per frame, is for the tools on USB (Kismet, Wireshark); the
         * phone has its probe requests as PROBE lines (on_probe, probe_from_dev), so none of it
         * goes over Bluetooth, where the app's own feed needs the room */
        rb_out_usb_line("C5DEV ", text, (size_t)len);
        break;
    case LINK_LINE_BAT: on_bat(c, text, len); break;
    case LINK_LINE_GPS: {                         /* the receiver's line (gps_core.h); older images send less */
        JsonDocument doc;
        if (deserializeJson(doc, text, len)) break;
        GpsLine g;
        g.present = !doc["gps"].is<int>();
        g.fix = (doc["fix"] | 0) == 1;
        g.lat = doc["lat"] | 0.0;
        g.lon = doc["lon"] | 0.0;
        g.hdop = doc["hdop"] | 99.0f;
        g.mps = doc["spd"] | -1.0f;               /* RMC's own speed and course */
        g.crs = doc["crs"] | -1.0f;
        g.sats = doc["sats"] | 0;
        g.q = doc["q"] | -1;
        g.dim = doc["dim"] | -1;
        g.inview = doc["inview"] | -1;
        g.trk = doc["trk"] | -1;
        g.cn0 = doc["cn0"] | -1;
        g.mrst = doc["mrst"] | -1;
        long age = doc["age"] | 0L;
        g.ageMs = age > 0 ? (uint32_t)age : 0;
        gpsOnboardLine(g);
        double utc = doc["utc"] | 0.0;            /* the fix's own time, carried on to the line */
        if (utc > 0 && g.fix) gpsClock(utc);
        break;
    }
    default: break;
    }
}
