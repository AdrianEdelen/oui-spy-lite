/*
 * rb_ble.cpp - Bluetooth LE console (Nordic UART service), see rb_ble.h.
 *
 * NimBLE callbacks run in the host task; they only move bytes and flags.
 * Notifications are sent from the shell loop (rb_ble_tick), straight through
 * the host API so a full mbuf pool is a retry, not a lost chunk.
 */
#include "rb_ble.h"

#include <NimBLEDevice.h>
#if defined(CONFIG_NIMBLE_CPP_IDF)
#include "services/gap/ble_svc_gap.h"
#include "host/ble_store.h"
#include "nimble/hci_common.h"
#else
#include "nimble/nimble/host/services/gap/include/services/gap/ble_svc_gap.h"
#include "nimble/nimble/host/include/host/ble_store.h"
#include "nimble/nimble/include/nimble/hci_common.h"
#endif
extern "C" int ble_hs_hci_cmd_tx(uint16_t opcode, const void *cmd, uint8_t cmd_len, void *rsp, uint8_t rsp_len);
#if !defined(CONFIG_NIMBLE_CPP_IDF)
#include "nimble/nimble/host/src/ble_hs_conn_priv.h"   /* the link's send queue and controller credits, for BLEDIAG */
extern "C" uint16_t ble_hs_hci_avail_pkts;
extern "C" void ble_hs_lock(void);
extern "C" void ble_hs_unlock(void);
extern "C" void ble_hs_wakeup_tx(void);
#endif
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_system.h>   /* esp_register_shutdown_handler */

#include "ble_pin_core.h"
#include "rb_mesh.h"
#include "rb_scan.h"
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "ui_kit.h"

#define BLE_NVS        "recon-ble"
#ifndef RB_BLE_NAME_FMT
#define RB_BLE_NAME_FMT "OUI-SPY Recon %s"   /* the Recon's advertised name; %s its node id */
#endif
#define NUS_SERVICE    "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define NUS_RX         "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define NUS_TX         "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"
#define TXQ_SIZE       (64 * 1024)   /* PSRAM: text plus whole FPV frames */
#define RXQ_SIZE       2048
#define PIN_SHOW_MS    60000UL
#ifdef BOARD_OUISPY_XIAO
#define OUISPY_PIN     123456   /* every board's until its owner sets one (the user's choice: a board with no
                                 * screen needs a PIN its owner knows without a cable) */
#endif
#define PAIR_TIMEOUT_MS 45000UL      /* an unpaired connection is dropped after this */
#define SUPV_WANT      1000          /* supervision timeout asked for, 10 ms units: 10 s (linkSturdy) */
/* Stack buffers (mbufs) the console's notifications always leave free. The pool is
 * shared with what comes in from the phone: when the console's stream took all 20, the
 * phone's writes were dropped on arrival, the app's connect timed out at its first write
 * and it gave up ("can't reach"); a busy feed did the same to a link that was up. */
#define MBUF_KEEP      6
/* Console packets the controller may hold at once, of its 12 link buffers: the rest stay free for
 * what the stack sends by itself (its answers to the phone, pairing). Fewer in flight is fewer
 * crossing a change the phone makes to the link, or the link's end (rb_ble_tick). At 2M and 15 ms
 * that is still about 90 KB/s, more than the console ever sends. */
#define INFLIGHT_MAX   6

static bool s_enabled = true, s_started;
static char s_name[24];

/* ---- the name and the address in the air ----
 * Shown by default, as before: the name, from the public address (NVS "nameon", true until set),
 * until a paired phone is proven to find a hidden board again by itself. Hidden when asked
 * (`blename off`, SETTINGS > PHONE > NAME IN SCANS): the adverts carry the console's service and
 * no name (the GAP device name,
 * which anyone who links can read, empty too), so a scanner nearby reads no OUI SPY or Recon in
 * them, and they come from a private address the controller makes new every 15 minutes, so an
 * address seen once can't be used to recognise the board later, nor its node id read off it (the
 * public address is the chip's, one off the node id; someone watching without a break still sees
 * one address end and the next begin in the same place). A paired phone was given the board's
 * identity key (IRK) when it paired, works out that each new address is this board, and links as
 * before.
 * The name shows while a pairing window is open: NAME_SHOW_MS after start-up on a board with no
 * screen, or on any board no phone is paired with; and when asked (SETTINGS > PHONE > NAME IN
 * SCANS on the Recon, `blename show`, a forget). It closes when a new phone pairs (a phone
 * paired before coming back leaves it open: one is being paired beside it). While it is open the
 * adverts come from the public address: the phone pairs with the board's fixed identity, the
 * address Android keeps for it. `blename on` shows the name always, from the public address (as
 * before), `blename off` hides both again. The payloads are kept here and given to the controller
 * again after every reset (NimBLE leaves a custom advert out when it restarts advertising after a
 * host sync: the Recon advertised nothing at all then). */
#define NAME_SHOW_MS 180000UL
static bool s_nameAlways;              /* NVS "nameon" */
static volatile uint32_t s_nameUntil;  /* the window's end (millis), 0: none */
static bool s_nameShown;               /* what the adverts carry now */
static uint8_t s_ownType = BLE_OWN_ADDR_PUBLIC;   /* the adverts' address now: public, or private (RPA) */

/* The identity key the private addresses are made from. Each board's own, made at random (NVS
 * "irk") whenever no phone is paired with it: new from the factory, and at every forget (a phone
 * that was paired, and knew the old key, can't follow the board after that). A board with phones
 * paired before this firmware keeps the key those phones were given: NimBLE's default, the same
 * on every NimBLE device and published in its source. Its addresses still change, and they tell
 * no one which board it is, but a scanner that knows that key can tell them from other devices'
 * and so keep track of one in sight. Forgetting the phones and pairing again gives it its own. */
extern "C" int ble_hs_pvcy_set_our_irk(const uint8_t *irk);
extern "C" int ble_hs_pvcy_our_irk(const uint8_t **out_irk);
extern "C" int ble_hs_misc_restore_irks(void);
extern "C" int ble_hs_pvcy_ensure_started(void);
extern "C" const uint8_t ble_hs_pvcy_default_irk[16];
#define RPA_SECS 900                   /* a new private address every 15 minutes, as phones do */
static uint8_t s_irk[16];
static volatile bool s_irkOwn;         /* s_irk is in use (else NimBLE's default) */
static volatile bool s_irkRetry;       /* the last try failed part way: the next forces it in */
static volatile int s_irkRc = -1;
static volatile bool s_irkLog;         /* (to say from the loop) */
static uint32_t s_irkTryAt;

static NimBLEServer *s_server;
static NimBLECharacteristic *s_tx;

/* One per link, written by the host task under s_linkMux. s_conn is the one
 * the console goes to (linkPick): the newest paired, subscribed link. */
typedef struct {
    uint16_t h;              /* BLE_HS_CONN_HANDLE_NONE: free */
    bool secure, sub;
    uint16_t mtu;
    uint32_t at;             /* connected (or last pairing timeout) at */
    uint32_t seq;            /* newest paired / subscribed / written wins */
    uint32_t subAt;          /* subscribed at (the first sync follows) */
    ble_addr_t peer;         /* the identity address once paired */
} link_t;
static link_t s_link[RB_BLE_LINKS];
static uint32_t s_seq;
static portMUX_TYPE s_linkMux = portMUX_INITIALIZER_UNLOCKED;

static struct ble_gap_event_listener s_gapL;          /* the link log (below) */
static int gapListen(struct ble_gap_event *e, void *);

/* The status of each link's last encryption change, from the GAP listener (it runs just
 * before the server's callbacks): onAuthenticationComplete tells a pairing that failed
 * from a link that died while it was being set up (only the first wants the phone to
 * forget the Recon). */
static struct { uint16_t h; int st; } s_enc[RB_BLE_LINKS + 1];
static int encStatus(uint16_t h)
{
    for (auto &e : s_enc)
        if (e.h == h) return e.st;
    return 0;
}
static void encNote(uint16_t h, int st)
{
    static uint8_t next;
    for (auto &e : s_enc)
        if (e.h == h) { e.st = st; return; }
    s_enc[next] = {h, st};
    next = (next + 1) % (RB_BLE_LINKS + 1);
}
static volatile bool s_lostNew, s_keyFailNew;

static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_secure, s_subscribed;   /* of s_conn */
static volatile uint16_t s_mtu = 23;           /* of s_conn */
static volatile uint32_t s_pin, s_pinAt;
static volatile bool s_pinMine;  /* s_pin is the owner's own (ble_pin_core.h): its digits are never shown */
static ble_pin_t s_own;          /* the owner's own PIN, and the wrong tries at it */
static portMUX_TYPE s_pinMux = portMUX_INITIALIZER_UNLOCKED;   /* these four, read and set together */
static bool s_pinAsked;          /* the host task's: a PIN was asked for in the pairing under way */
static volatile bool s_pinUsed;  /* a phone paired with the PIN while another link was still unsecured */
static volatile bool s_pinNew, s_pairedNew, s_failNew, s_failSeen, s_replacedNew;
static volatile bool s_pairedPin;           /* the one paired just now typed a PIN: a phone new to the board */

/* ---------------------------------------------------------------- queues */
static uint8_t *s_txq;
static size_t s_txHead, s_txTail;      /* bytes in [tail, head) */
static bool s_txSkipLine;              /* overflowed: drop to the next '\n' */
static portMUX_TYPE s_txMux = portMUX_INITIALIZER_UNLOCKED;

/* Throughput statistics and the link-speed request (rb_ble.h). */
static uint64_t s_putTotal, s_sentTotal;     /* bytes ever queued / ever handed to notify */
static uint32_t s_notifies, s_stalls, s_ticks, s_noMbuf;
static uint32_t s_nWedge;                /* controller resets for a wedged send path (wedgeCheck) */
static uint32_t s_txBlockedAt;     /* the first pass that could send nothing (0: sending) */
static bool s_txBlockedSaid;
/* Every phone link asks for the fast settings once it is paired: 2M PHY, 251-byte link
 * packets, an 11.25-15 ms interval (linkFast). Everything the Recon prints goes to the app
 * over this link, and at the phone's own 30 ms with short packets a busy wardrive feed
 * overran it; with the S3's radio free of scans (the C5 runs them) the faster link costs
 * nothing. `fpv blelink 0` still turns it off. */
static bool s_fastWant = true, s_fastDone;
/* Credits the controller never gave back, of s_conn (lostTrack): only counted, never given back. */
static int s_lost;
static int s_lostOut = -1;
static uint32_t s_lostNotif, s_lostSince, s_nLost, s_nCapped;

static uint8_t s_rxq[RXQ_SIZE];
static volatile uint16_t s_rxHead, s_rxTail;
static portMUX_TYPE s_rxMux = portMUX_INITIALIZER_UNLOCKED;

static size_t txUsed(void) { return (s_txHead + TXQ_SIZE - s_txTail) % TXQ_SIZE; }
static size_t txFree(void) { return TXQ_SIZE - 1 - txUsed(); }

static void txPut(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        s_txq[s_txHead] = b[i];
        s_txHead = (s_txHead + 1) % TXQ_SIZE;
    }
    s_putTotal += n;
}

static void txClear(void)
{
    portENTER_CRITICAL(&s_txMux);
    s_txHead = s_txTail = 0;
    s_txSkipLine = false;
    s_putTotal = s_sentTotal;
    portEXIT_CRITICAL(&s_txMux);
}

/* ------------------------------------------------------------------ links */
static void linksInit(void)
{
    for (auto &l : s_link) l.h = BLE_HS_CONN_HANDLE_NONE;
}

static link_t *linkFind(uint16_t h)
{
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE && l.h == h) return &l;
    return nullptr;
}

static int linkCount(bool pairedOnly)
{
    int n = 0;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE && (!pairedOnly || l.secure)) n++;
    portEXIT_CRITICAL(&s_linkMux);
    return n;
}

/* Who gets the console: the newest paired, subscribed link; else the newest
 * paired one (a bonded phone that reconnects may never write its CCCD again:
 * Android restores the subscription on its side and just listens); else the
 * newest link at all (so the state reads pairing). A change starts a clean
 * queue. */
static void linkPick(void)
{
    uint16_t best = BLE_HS_CONN_HANDLE_NONE, mtu = 23;
    bool sec = false, sub = false;
    uint32_t bs = 0;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE && l.secure && l.sub && l.seq >= bs) {
            best = l.h, bs = l.seq, mtu = l.mtu, sec = true, sub = true;
        }
    if (best == BLE_HS_CONN_HANDLE_NONE)
        for (auto &l : s_link)
            if (l.h != BLE_HS_CONN_HANDLE_NONE && l.secure && l.seq >= bs) {
                best = l.h, bs = l.seq, mtu = l.mtu, sec = true, sub = l.sub;
            }
    if (best == BLE_HS_CONN_HANDLE_NONE)
        for (auto &l : s_link)
            if (l.h != BLE_HS_CONN_HANDLE_NONE && l.seq >= bs) {
                best = l.h, bs = l.seq, mtu = l.mtu, sec = l.secure, sub = l.sub;
            }
    portEXIT_CRITICAL(&s_linkMux);
    bool moved = best != s_conn;
    s_conn = best;
    s_secure = sec;
    s_subscribed = sub;
    s_mtu = mtu;
    if (moved) {
        txClear();
        s_fastDone = false;
        s_lost = 0;
        s_lostOut = -1;
    }
}

/* Advertise only while no phone is linked, fast (20-30 ms) so a phone finds the Recon at
 * once; the moment one links the controller stops advertising by itself and it stays off
 * until that link ends (a phone that closes the link is answered at once, one that vanished
 * after the 10 s supervision timeout). Advertising beside a live link, and above all
 * restarting it with a link up, left the ESP32-S3's controller losing packet completions
 * one by one until the link could send nothing (rb_ble_tick's wedge check): one phone at a
 * time, and a link that keeps working. */
#define ADV_FAST_MIN 32                  /* 0.625 ms units: 20-30 ms */
#define ADV_FAST_MAX 48

/* Every link's end restarts the controller before the next link (freshTick): set when a link
 * ends, until the host syncs again. No advertising meanwhile, so no phone links to the old one. */
static volatile bool s_freshWant, s_freshOn, s_freshDone;
static uint32_t s_freshAt, s_nFresh;

static volatile bool s_bye;                          /* restarting on purpose (byeLinks) */

static bool advWanted(void) { return linkCount(false) == 0 && !s_freshWant && !s_freshOn && !s_bye; }

static void advKeep(void)
{
    if (!s_started) return;
    if (advWanted()) NimBLEDevice::startAdvertising();
    else if (ble_gap_adv_active()) NimBLEDevice::getAdvertising()->stop();
}

/* Paired is enough: a notify reaches a phone listening on its side whether or
 * not it wrote the CCCD this connection (see linkPick). */
bool rb_ble_ready(void) { return s_txq && s_conn != BLE_HS_CONN_HANDLE_NONE && s_secure; }
bool rb_ble_connected(void) { return s_conn != BLE_HS_CONN_HANDLE_NONE; }

void rb_ble_text(const uint8_t *b, size_t n)
{
    if (!rb_ble_ready() || !n) return;
    portENTER_CRITICAL(&s_txMux);
    size_t i = 0;
    while (i < n) {
        if (s_txSkipLine) {
            while (i < n && b[i] != '\n') i++;
            if (i < n) { i++; s_txSkipLine = false; }
            continue;
        }
        /* up to and including the next newline */
        size_t j = i;
        while (j < n && b[j] != '\n') j++;
        size_t len = (j < n ? j + 1 : n) - i;
        if (len > txFree()) {
            s_txSkipLine = true;
            if (j < n) { i = j + 1; s_txSkipLine = false; } else i = n;
            continue;
        }
        txPut(b + i, len);
        i += len;
    }
    portEXIT_CRITICAL(&s_txMux);
}

bool rb_ble_packet(const uint8_t *pkt, size_t n)
{
    if (!rb_ble_ready()) return false;
    bool ok = false;
    portENTER_CRITICAL(&s_txMux);
    if (n <= txFree()) { txPut(pkt, n); ok = true; }
    portEXIT_CRITICAL(&s_txMux);
    return ok;
}

size_t rb_ble_room(void)
{
    if (!rb_ble_ready()) return 0;
    portENTER_CRITICAL(&s_txMux);
    size_t f = txFree();
    portEXIT_CRITICAL(&s_txMux);
    return f;
}

size_t rb_ble_queued(void)
{
    if (!rb_ble_ready()) return 0;
    portENTER_CRITICAL(&s_txMux);
    size_t u = txUsed();
    portEXIT_CRITICAL(&s_txMux);
    return u;
}

int rb_ble_read(void)
{
    int c = -1;
    portENTER_CRITICAL(&s_rxMux);
    if (s_rxHead != s_rxTail) {
        c = s_rxq[s_rxTail];
        s_rxTail = (s_rxTail + 1) % RXQ_SIZE;
    }
    portEXIT_CRITICAL(&s_rxMux);
    return c;
}

/* ------------------------------------------------- knowing a paired phone */
/* A paired phone connects from a private address that changes every few minutes; the
 * controller turns it back into the phone's identity with the keys it was given at pairing
 * (address resolution), and only then can the Recon find that phone's pairing.
 *
 * NimBLE 1.4.3 switches address resolution on only when its own IRK changes, which is the
 * first sync after power-up. A host reset (NimBLE resets itself when the controller misses an
 * HCI deadline under radio load; linkHealth resets it when advertising will not start) puts
 * the controller through an HCI reset, which switches resolution off, and the syncs after it
 * left it off: from then until a restart every paired phone looked like a stranger, the Recon
 * had no keys for it, and the phone was asked to pair again on every connect. hostSync turns
 * it back on at every sync, after NimBLE has put the paired phones back in the list and before
 * advertising and scans restart (the controller refuses the command while either runs). */
static void (*s_syncNext)(void);
static void (*s_resetNext)(int);
static volatile uint32_t s_nHostReset, s_nKeyFail;
static volatile int s_hostResetWhy, s_rpaRc = -1;
static volatile bool s_hostResetNew, s_rpaNew, s_keyFailRpa;
static volatile uint8_t s_rlSize;          /* the controller's resolving list (0: not read yet) */

static void rlRead(void)
{
    uint8_t n = 0;
    if (ble_hs_hci_cmd_tx(BLE_HCI_OP(BLE_HCI_OGF_LE, BLE_HCI_OCF_LE_RD_RESOLV_LIST_SIZE), nullptr, 0, &n, 1) == 0) s_rlSize = n;
}

static void advPayloads(bool named);
static bool nameWanted(uint32_t now);
static volatile bool s_startedSync;    /* (s_started, for the host task) */

/* The identity key into the controller (either task; nothing on this radio's air meanwhile: the
 * controller refuses the resolving list's commands while it advertises or scans). A new key
 * clears the list, so the paired phones' keys go back in after it. NimBLE keeps the key before
 * the controller has taken it, so after a refusal the next try first moves it off that key. */
static int irkApply(void)
{
    const uint8_t *want = s_irkOwn ? s_irk : ble_hs_pvcy_default_irk;
    const uint8_t *cur = nullptr;
    ble_hs_pvcy_our_irk(&cur);
    bool in = cur && memcmp(cur, want, 16) == 0;
    int rc = 0;
    if (!in || s_irkRetry) {
        if (in) {
            uint8_t off[16];
            memcpy(off, want, 16);
            off[0] ^= 0xFF;
            ble_hs_pvcy_set_our_irk(off);
        }
        rc = ble_hs_pvcy_set_our_irk(want);
        if (rc == 0) rc = ble_hs_misc_restore_irks();
    }
    /* the rotation: NimBLE sets its own timeout the first time a private address is used, so it
     * is started here first and the 15 minutes set after it (a reset puts the controller's
     * default back, 15 minutes too) */
    if (rc == 0) rc = ble_hs_pvcy_ensure_started();
    if (rc == 0) {
        uint16_t tmo = RPA_SECS;
        rc = ble_hs_hci_cmd_tx(BLE_HCI_OP(BLE_HCI_OGF_LE, BLE_HCI_OCF_LE_SET_RPA_TMO), &tmo, 2, nullptr, 0);
    }
    s_irkRetry = rc != 0;
    s_irkRc = rc;
    s_irkLog = true;
    return rc;
}

/* A new own key, used only once it is saved: a phone given a key that a restart then loses could
 * never find the board again (a full NVS keeps NimBLE's default instead, and says so). */
static void irkNew(void)
{
    uint8_t k[16];
    esp_fill_random(k, sizeof(k));           /* (the true RNG: the radio is on) */
    Preferences p;
    bool saved = false;
    if (p.begin(BLE_NVS, false)) {
        saved = p.putBytes("irk", k, sizeof(k)) == sizeof(k);
        p.end();
    }
    if (saved) {
        memcpy(s_irk, k, sizeof(k));
        s_irkOwn = true;
    } else if ((bool)::Serial) {
        ::Serial.println("[BLE] the board's own address key could not be saved (NVS full?): NimBLE's default key stays");
    }
    memset(k, 0, sizeof(k));
}

static void irkPut(void);   /* irkApply from the loop, the scans and adverts stopped around it */

static void hostSync(void)
{
    if (s_freshOn) s_freshDone = true;         /* the restart a link's end asked for (freshTick says so) */
    s_freshOn = false;
    s_freshWant = false;                       /* whatever reset it, the controller is new */
    if (s_startedSync) {
        irkApply();                    /* the reset put NimBLE's default key back in */
        advPayloads(s_nameShown);      /* (a reset forgot them: before advertising starts again) */
    }
    uint8_t on = 1;
    s_rpaRc = ble_hs_hci_cmd_tx(BLE_HCI_OP(BLE_HCI_OGF_LE, BLE_HCI_OCF_LE_SET_ADDR_RES_EN), &on, 1, nullptr, 0);
    s_rpaNew = true;
    rlRead();
    if (s_syncNext) s_syncNext();
}

static void hostReset(int why)
{
    if (!s_freshOn) {                          /* (the restart at a link's end is no fault: BLEDIAG "fresh") */
        s_nHostReset++;
        s_hostResetWhy = why;
        s_hostResetNew = true;
    }
    if (s_resetNext) s_resetNext(why);
}

/* NimBLE keeps CONFIG_BT_NIMBLE_MAX_BONDS pairings, and when one more phone pairs it drops
 * the one that paired FIRST, however much it is used: the phone in daily use could be the
 * one forgotten (and asked to pair again). The Recon notes when each paired phone last
 * linked (NVS, written only when a different phone becomes the newest) and the one unused
 * the longest goes, never one linked now. */
#define BOND_MAX CONFIG_BT_NIMBLE_MAX_BONDS
typedef struct __attribute__((packed)) {
    uint8_t type, val[6];
    uint32_t seq;               /* 0: free */
} seen_t;
static seen_t s_seen[BOND_MAX];
static uint32_t s_seenSeq;
static volatile bool s_seenDirty, s_evictNew;
static portMUX_TYPE s_seenMux = portMUX_INITIALIZER_UNLOCKED;
static ble_addr_t s_evicted;
static uint32_t s_nEvict;

static bool seenIs(const seen_t &s, const ble_addr_t *a) { return s.seq && s.type == a->type && !memcmp(s.val, a->val, 6); }

static void seenLoad(void)
{
    Preferences p;
    p.begin(BLE_NVS, true);
    if (p.isKey("seen") && p.getBytesLength("seen") == sizeof(s_seen)) p.getBytes("seen", s_seen, sizeof(s_seen));
    p.end();
    for (auto &s : s_seen)
        if (s.seq > s_seenSeq) s_seenSeq = s.seq;
}

static void seenTouch(const ble_addr_t *a)
{
    portENTER_CRITICAL(&s_seenMux);
    int at = -1, slot = 0;
    for (int i = 0; i < BOND_MAX; i++) {
        if (seenIs(s_seen[i], a)) at = i;
        if (s_seen[i].seq < s_seen[slot].seq) slot = i;
    }
    if (at < 0 || s_seen[at].seq != s_seenSeq) {          /* not the newest already */
        if (at < 0) {
            at = slot;
            s_seen[at].type = a->type;
            memcpy(s_seen[at].val, a->val, 6);
        }
        s_seen[at].seq = ++s_seenSeq;
        s_seenDirty = true;
    }
    portEXIT_CRITICAL(&s_seenMux);
}

static uint32_t seenOf(const ble_addr_t *a)
{
    uint32_t s = 0;
    portENTER_CRITICAL(&s_seenMux);
    for (auto &e : s_seen)
        if (seenIs(e, a)) s = e.seq;
    portEXIT_CRITICAL(&s_seenMux);
    return s;
}

static bool peerLinked(const ble_addr_t *a)
{
    bool on = false;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE && l.secure && ble_addr_cmp(&l.peer, a) == 0) on = true;
    portEXIT_CRITICAL(&s_linkMux);
    return on;
}

/* The store is full and a pairing (or a paired phone's subscription) must go in: forget
 * the paired phone unused the longest, never [keep] and, while any other is left, never
 * one linked now. Each success removes a pairing, so NimBLE's retry loop always ends. */
static int evictStale(const ble_addr_t *keep)
{
    ble_addr_t peers[BOND_MAX];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, BOND_MAX) != 0 || n <= 0) return BLE_HS_ENOENT;
    for (int pass = 0; pass < 2; pass++) {
        int pick = -1;
        uint32_t best = UINT32_MAX;
        for (int i = 0; i < n; i++) {
            if (keep && ble_addr_cmp(&peers[i], keep) == 0) continue;
            if (pass == 0 && peerLinked(&peers[i])) continue;
            uint32_t s = seenOf(&peers[i]);
            if (s < best) best = s, pick = i;
        }
        if (pick < 0) continue;
        int rc = ble_gap_unpair(&peers[pick]);
        if (rc == 0) {
            s_evicted = peers[pick];
            s_nEvict++;
            s_evictNew = true;
        }
        return rc;
    }
    return BLE_HS_ENOENT;
}

static int storeStatus(struct ble_store_status_event *ev, void *arg)
{
    if (ev->event_code == BLE_STORE_EVENT_OVERFLOW) {
        const ble_addr_t *keep = nullptr;
        switch (ev->overflow.obj_type) {
        case BLE_STORE_OBJ_TYPE_OUR_SEC:
        case BLE_STORE_OBJ_TYPE_PEER_SEC: keep = &ev->overflow.value->sec.peer_addr; break;
        case BLE_STORE_OBJ_TYPE_CCCD: keep = &ev->overflow.value->cccd.peer_addr; break;
        default: break;
        }
        if (keep && evictStale(keep) == 0) return 0;
    }
    return ble_store_util_status_rr(ev, arg);      /* anything else: NimBLE's own answer */
}

/* ------------------------------------------------------------- callbacks */
static bool connSecure(ble_gap_conn_desc *d) { return d && d->sec_state.encrypted && d->sec_state.authenticated; }

class ServerCb : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer *srv, ble_gap_conn_desc *d) override
    {
        bool sec = connSecure(d), room = false;
        portENTER_CRITICAL(&s_linkMux);
        for (auto &l : s_link)
            if (l.h == BLE_HS_CONN_HANDLE_NONE) {
                l.h = d->conn_handle;
                l.secure = sec;
                l.sub = false;
                l.mtu = 23;
                l.at = millis();
                l.seq = ++s_seq;
                l.peer = d->peer_id_addr;
                room = true;
                break;
            }
        portEXIT_CRITICAL(&s_linkMux);
        if (!room) {                       /* the stack let in more than we track */
            srv->disconnect(d->conn_handle);
            return;
        }
        if (!sec) NimBLEDevice::startSecurity(d->conn_handle);
        linkPick();
        advKeep();
    }
    void onDisconnect(NimBLEServer *srv, ble_gap_conn_desc *d) override
    {
        bool pairing = false;
        portENTER_CRITICAL(&s_linkMux);
        for (auto &l : s_link) {
            if (l.h == d->conn_handle) l.h = BLE_HS_CONN_HANDLE_NONE;
            else if (l.h != BLE_HS_CONN_HANDLE_NONE && !l.secure) pairing = true;
        }
        portEXIT_CRITICAL(&s_linkMux);
        /* the PIN stays up when a try drops: a phone retries at once and needs the same number
         * (it goes when a phone pairs, or its time is up: the tick). One a phone has paired with
         * goes once no unsecured link is left. */
        if (!pairing && s_pinUsed) {
            s_pin = 0;
            s_pinUsed = false;
        }
        if (!pairing) s_pinAsked = false;  /* a try that dropped before it completed asked for nothing now */
        linkPick();
        if (advWanted()) {                 /* the name as it should be now, before the adverts start again */
            bool named = nameWanted(millis());
            if (named != s_nameShown) advPayloads(named);
        }
        advKeep();
    }
    void onMTUChange(uint16_t mtu, ble_gap_conn_desc *d) override
    {
        portENTER_CRITICAL(&s_linkMux);
        link_t *l = linkFind(d->conn_handle);
        if (l) l->mtu = mtu;
        portEXIT_CRITICAL(&s_linkMux);
        if (d->conn_handle == s_conn) s_mtu = mtu;
    }
    uint32_t onPassKeyRequest() override
    {
        s_pinAsked = true;
#ifdef BOARD_OUISPY_XIAO
        /* Its owner's, or 123456. Held after too many wrong tries: one nobody is told, so no new
         * phone pairs until it is set again or the board restarts. */
        uint32_t any = 100000 + esp_random() % 900000, pin;
        portENTER_CRITICAL(&s_pinMux);
        s_pinMine = ble_pin_asks_own(&s_own);
        pin = s_pinMine ? s_own.own : ble_pin_held(&s_own) ? any : OUISPY_PIN;
        s_pin = pin;
        s_pinAt = millis();
        portEXIT_CRITICAL(&s_pinMux);
        s_pinNew = true;
        return pin;
#else
        /* One PIN for every try while it is on the screen: a phone retries at once after a
         * cancel (Android asks again on every connect), and a new number each time, up for a
         * second or two, could never be typed (2026-12-07: endless pairing requests, no PIN to
         * be seen). A new one when the last has less than 30 s left, the phone's own time to
         * type it, so a number never goes from the screen while a phone still waits on it; and
         * after a wrong one (onAuthenticationComplete: a PIN tried wrong is never asked for
         * again, as each try gives away part of it).
         * The owner's own (ble_pin_core.h) is known to whoever pairs and stays the same: the
         * screen says to type it, its minute from each time a phone asks. */
        uint32_t now = millis(), pin;
        bool made = false;
        portENTER_CRITICAL(&s_pinMux);
        const bool mine = ble_pin_asks_own(&s_own);
        pin = mine == s_pinMine ? s_pin : 0;
        uint32_t at = s_pinAt;
        if (mine) {
            made = !pin;
            pin = s_own.own;
            s_pinAt = now;
        } else if (!pin || ((int32_t)(now - at) >= 0 && now - at > PIN_SHOW_MS - 30000UL)) {
            pin = 100000 + esp_random() % 900000;
            s_pinAt = now;
            made = true;
        }
        s_pinMine = mine;
        s_pin = pin;
        portEXIT_CRITICAL(&s_pinMux);
        if (made) {
            s_pinUsed = false;
            s_pinNew = true;               /* (beeps and logs once per new PIN) */
        }
        return pin;
#endif
    }
    void onAuthenticationComplete(ble_gap_conn_desc *d) override
    {
        bool sec = connSecure(d);
        bool keyed = s_pinAsked;              /* a PIN was asked for: a phone pairing anew, not one coming back */
        s_pinAsked = false;
        uint16_t stale[RB_BLE_LINKS];
        int nStale = 0;
        bool pairing = false;
        portENTER_CRITICAL(&s_linkMux);
        link_t *me = linkFind(d->conn_handle);
        if (me) {
            me->secure = sec;
            me->peer = d->peer_id_addr;       /* resolved to the phone's identity now */
            me->seq = ++s_seq;
        }
        for (auto &l : s_link) {
            if (l.h == BLE_HS_CONN_HANDLE_NONE || l.h == d->conn_handle) continue;
            /* the same phone's older link: it reconnected before that one timed out */
            if (sec && ble_addr_cmp(&l.peer, &d->peer_id_addr) == 0) stale[nStale++] = l.h;
            else if (!l.secure) pairing = true;
        }
        portEXIT_CRITICAL(&s_linkMux);
        /* paired: the box goes; with another link still unsecured (a phone's old link, not yet
         * timed out, under an address that did not resolve) when that one goes. A failed try
         * leaves it up, unless the PIN was wrong (below). */
        if (sec && keyed) {
            portENTER_CRITICAL(&s_pinMux);
            ble_pin_paired(&s_own);
            portEXIT_CRITICAL(&s_pinMux);
            if (!pairing) s_pin = 0;
            else s_pinUsed = true;
        }
        for (int i = 0; i < nStale; i++) NimBLEDevice::getServer()->disconnect(stale[i]);
        if (nStale) s_replacedNew = true;
        if (sec) {
            if (keyed) s_pairedPin = true;
            s_pairedNew = true;
            seenTouch(&d->peer_id_addr);
            if (keyed) s_nameUntil = 0;       /* a new phone has the board: the pairing window closes */
        } else {
            int st = encStatus(d->conn_handle);
            /* the link died while it was being secured (out of range, the radio busy, the
             * phone gone): nothing wrong with the pairing, so no "forget the Recon" (it
             * told people to throw away a good pairing) */
            bool lost = st == BLE_HS_ENOTCONN || st == BLE_HS_ETIMEOUT_HCI || st == BLE_HS_EOS || st == BLE_HS_ECONTROLLER ||
                        st == BLE_HS_ENOTSYNCED || st == BLE_HS_ERR_HCI_BASE + 0x08 || st == BLE_HS_ERR_HCI_BASE + 0x13 ||
                        st == BLE_HS_ERR_HCI_BASE + 0x16 || st == BLE_HS_ERR_HCI_BASE + 0x22 || st == BLE_HS_ERR_HCI_BASE + 0x3E;
            if (lost) s_lostNew = true;
            else {
                /* A wrong PIN: never asked for again. LE Secure Connections checks a PIN a bit a
                 * round and stops at the first wrong one, so a PIN kept after a wrong try lets
                 * whoever tries learn it a bit a try: some 11-21 tries and it bonds. A new one
                 * (shown at once) for the next try; a cancel or a timeout keeps the number. The
                 * owner's own cannot change by itself: it is held after a few (ble_pin_core.h). */
                if (st == BLE_HS_SM_US_ERR(BLE_SM_ERR_CONFIRM_MISMATCH) || st == BLE_HS_SM_PEER_ERR(BLE_SM_ERR_CONFIRM_MISMATCH)) {
                    portENTER_CRITICAL(&s_pinMux);
                    ble_pin_wrong(&s_own, s_pinMine);
                    s_pin = 0;
                    portEXIT_CRITICAL(&s_pinMux);
                }
                /* the phone's keys for the Recon are ones the Recon no longer has: only
                 * forgetting it on the phone mends that; any other failure (a wrong PIN, no
                 * PIN typed in time) just wants another go */
                s_keyFailNew = st == BLE_HS_ERR_HCI_BASE + 0x06 || st == BLE_HS_ERR_HCI_BASE + 0x05;
                if (s_keyFailNew) {
                    s_nKeyFail++;
                    /* from a private address the controller did not turn into an identity:
                     * the Recon may hold this phone's pairing and not have recognised it */
                    s_keyFailRpa = d->peer_id_addr.type == BLE_ADDR_RANDOM && (d->peer_id_addr.val[5] & 0xC0) == 0x40;
                }
                s_failNew = s_failSeen = true;
                NimBLEDevice::getServer()->disconnect(d->conn_handle);
            }
        }
        linkPick();
    }
};

class TxCb : public NimBLECharacteristicCallbacks {
    void onSubscribe(NimBLECharacteristic *c, ble_gap_conn_desc *d, uint16_t sub) override
    {
        /* kept even before pairing (the phone may subscribe first); nothing is
         * sent until the link is secure (rb_ble_ready) */
        bool on = (sub & 1) != 0;
        if (on && !connSecure(d)) NimBLEDevice::startSecurity(d->conn_handle);
        portENTER_CRITICAL(&s_linkMux);
        link_t *l = linkFind(d->conn_handle);
        if (l) {
            if (connSecure(d)) l->secure = true;   /* encrypted already: no wait for the auth callback */
            l->sub = on;
            if (on) { l->seq = ++s_seq; l->subAt = millis(); }
        }
        portEXIT_CRITICAL(&s_linkMux);
        uint16_t was = s_conn;
        linkPick();
        if (s_conn == was && d->conn_handle == s_conn) txClear();   /* subscribed again: start clean */
    }
};

class RxCb : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *c, ble_gap_conn_desc *d) override
    {
        if (!connSecure(d)) return;
        /* the link is encrypted (this write proves it) though its auth callback may not have
         * run yet: mark it secure now, so the console sends to it at once */
        {
            bool changed = false;
            portENTER_CRITICAL(&s_linkMux);
            link_t *l = linkFind(d->conn_handle);
            if (l && !l->secure) { l->secure = true; l->peer = d->peer_id_addr; changed = true; }
            portEXIT_CRITICAL(&s_linkMux);
            if (changed) {
                linkPick();
                seenTouch(&d->peer_id_addr);
            }
        }
        if (d->conn_handle != s_conn || !s_secure) {   /* the phone in use takes the console */
            /* A bonded phone that reconnects never writes its CCCD again (Android restores
             * the subscription and just listens; NimBLE restores it from the bond), so
             * waiting for a subscribe here kept the console on its old, dead link until that
             * timed out: the phone wrote for a minute or more and heard nothing. A secure
             * write is the phone talking on this link: it listens here. */
            portENTER_CRITICAL(&s_linkMux);
            link_t *l = linkFind(d->conn_handle);
            if (l) {
                l->sub = true;
                l->seq = ++s_seq;
                if (!l->subAt) l->subAt = millis();
            }
            portEXIT_CRITICAL(&s_linkMux);
            linkPick();
            if ((bool)::Serial) ::Serial.printf("[BLE] the phone wrote on a newer link: the console moves to it\n");
        }
        std::string v = c->getValue();
        portENTER_CRITICAL(&s_rxMux);
        for (char ch : v) {
            uint16_t next = (s_rxHead + 1) % RXQ_SIZE;
            if (next == s_rxTail) break;      /* full: the rest is lost, the line will fail */
            s_rxq[s_rxHead] = (uint8_t)ch;
            s_rxHead = next;
        }
        portEXIT_CRITICAL(&s_rxMux);
    }
};

/* ------------------------------------------------------------- settings */
bool rb_ble_enabled(void) { return s_enabled; }

void rb_ble_set_enabled(bool on)
{
    s_enabled = on;
    Preferences p;
    p.begin(BLE_NVS, false);
    p.putBool("on", on);
    p.end();
}

void rb_ble_drop(void)
{
    if (!s_started) return;
    uint16_t hs[RB_BLE_LINKS];
    int n = 0;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE) hs[n++] = l.h;
    portEXIT_CRITICAL(&s_linkMux);
    for (int i = 0; i < n; i++) NimBLEDevice::getServer()->disconnect(hs[i]);
}

void rb_ble_forget(void)
{
    if (!s_started) return;
    rb_ble_drop();
    NimBLEDevice::deleteAllBonds();
    portENTER_CRITICAL(&s_seenMux);
    memset(s_seen, 0, sizeof(s_seen));
    s_seenSeq = 0;
    s_seenDirty = true;
    portEXIT_CRITICAL(&s_seenMux);
    irkNew();                             /* a new identity key: no phone that knew the old one can follow the board */
    irkPut();                             /* (now, before a phone pairs and is given a key) */
    rb_ble_name_window();                 /* (no phone knows it now: one is about to pair) */
}

int rb_ble_phones(void) { return linkCount(true); }
int rb_ble_links(void) { return linkCount(false); }

const char *rb_ble_peer(int i)
{
    static char out[18];
    out[0] = 0;
    ble_addr_t a;
    bool got = false;
    portENTER_CRITICAL(&s_linkMux);
    int k = 0;
    for (int pass = 0; pass < 2 && !got; pass++)   /* the console's link first */
        for (auto &l : s_link) {
            if (l.h == BLE_HS_CONN_HANDLE_NONE || !l.secure || (pass == 0) != (l.h == s_conn)) continue;
            if (k++ == i) { a = l.peer; got = true; break; }
        }
    portEXIT_CRITICAL(&s_linkMux);
    if (got)
        snprintf(out, sizeof(out), "%02X:%02X:%02X:%02X:%02X:%02X", a.val[5], a.val[4], a.val[3], a.val[2], a.val[1], a.val[0]);
    return out;
}

bool rb_ble_pair_failed(void)
{
    bool f = s_failSeen;
    s_failSeen = false;
    return f;
}

const char *rb_ble_name(void) { return s_name; }

static bool nameWanted(uint32_t now)
{
    uint32_t u = s_nameUntil;
    return s_nameAlways || (u && (int32_t)(u - now) > 0);
}

/* The adverts: the console's service, and the name only when it shows (the scan response). */
static void advPayloads(bool named)
{
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    /* the address with it: public while the name shows, private otherwise. A change needs the
     * adverts stopped (they run only from the loop's tick here: nothing is on the air at a sync,
     * at start or at a disconnect) */
    uint8_t type = named ? BLE_OWN_ADDR_PUBLIC : BLE_OWN_ADDR_RPA_PUBLIC_DEFAULT;
    bool restart = false;
    if (type != s_ownType) {
        restart = ble_gap_adv_active();
        if (restart) adv->stop();
        NimBLEDevice::setOwnAddrType(type);
        s_ownType = type;
    }
    NimBLEAdvertisementData ad, sr;
    ad.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
    ad.setCompleteServices(NimBLEUUID(NUS_SERVICE));
    if (named) sr.setName(s_name);
    adv->setAdvertisementData(ad);
    adv->setScanResponseData(sr);
    ble_svc_gap_device_name_set(named ? s_name : "");
    s_nameShown = named;
    if (restart) adv->start();
}

bool rb_ble_name_always(void) { return s_nameAlways; }

void rb_ble_set_name_always(bool on)
{
    s_nameAlways = on;
    if (!on) s_nameUntil = 0;
    Preferences p;
    if (p.begin(BLE_NVS, false)) {
        p.putBool("nameon", on);
        p.end();
    }
}

void rb_ble_name_window(void)
{
    uint32_t u = millis() + NAME_SHOW_MS;
    s_nameUntil = u ? u : 1;
}

uint32_t rb_ble_name_window_left(void)
{
    uint32_t u = s_nameUntil, now = millis();
    return u && (int32_t)(u - now) > 0 ? u - now : 0;
}

bool rb_ble_name_shown(void) { return s_nameShown; }

const char *rb_ble_state(void)
{
    if (!s_started) return "off";
    if (!rb_ble_links()) return "advertising";
    if (!rb_ble_phones()) return "pairing";
    return "connected";
}

uint32_t rb_ble_pin(void)
{
    portENTER_CRITICAL(&s_pinMux);
    uint32_t v = s_pinMine ? 0 : s_pin;
    portEXIT_CRITICAL(&s_pinMux);
    return v;
}

/* The owner's own PIN (ble_pin_core.h), kept in NVS as "pin". An OUI SPY's 123456 is the board's, set or not. */
static void ownLoad(void)
{
    Preferences p;
    uint32_t v = 0;
    if (p.begin(BLE_NVS, true)) {
        v = p.getUInt("pin", 0);
        p.end();
    }
#ifdef BOARD_OUISPY_XIAO
    if (v == OUISPY_PIN) v = 0;
#endif
    portENTER_CRITICAL(&s_pinMux);
    ble_pin_set(&s_own, ble_pin_ok(v) ? v : 0);
    portEXIT_CRITICAL(&s_pinMux);
}

uint32_t rb_ble_own_pin(void)
{
    portENTER_CRITICAL(&s_pinMux);
    uint32_t v = s_own.own;
    portEXIT_CRITICAL(&s_pinMux);
    return v;
}

bool rb_ble_own_pin_held(void)
{
    portENTER_CRITICAL(&s_pinMux);
    bool h = ble_pin_held(&s_own);
    portEXIT_CRITICAL(&s_pinMux);
    return h;
}

bool rb_ble_set_own_pin(uint32_t pin)
{
#ifdef BOARD_OUISPY_XIAO
    if (pin == OUISPY_PIN) pin = 0;
#endif
    if (pin && !ble_pin_ok(pin)) return false;
    Preferences p;
    if (!p.begin(BLE_NVS, false)) return false;
    bool ok = pin ? p.putUInt("pin", pin) == sizeof(uint32_t) : (!p.isKey("pin") || p.remove("pin"));
    p.end();
    if (!ok) return false;
    portENTER_CRITICAL(&s_pinMux);
    ble_pin_set(&s_own, pin);
    s_pin = 0;                    /* a pairing under way started with the last one: the next try asks anew */
    portEXIT_CRITICAL(&s_pinMux);
    return true;
}

/* ----------------------------------------------------------------- start */
/* A restart on purpose (esp_restart runs this first: USR1 held, the app's or a menu's, after an update):
 * each phone's link ended as it should be, so the phone knows at once and looks for the board while it
 * starts, and is back by the time its menu shows. Left alone it believed in its link for the supervision
 * timeout's 10 s. No adverts meanwhile: nothing links to a board on its way out. */
static void byeLinks(void)
{
    if (!s_started) return;
    s_bye = true;
    uint16_t h[RB_BLE_LINKS];
    int n = 0;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE) h[n++] = l.h;
    portEXIT_CRITICAL(&s_linkMux);
    for (int i = 0; i < n; i++) ble_gap_terminate(h[i], BLE_ERR_REM_USER_CONN_TERM);
    for (int i = 0; n && i < 50 && linkCount(false) > 0; i++) vTaskDelay(pdMS_TO_TICKS(5));   /* a few of the link's intervals */
}

void rb_ble_begin(void)
{
    char id[7];
    rbmesh_self_id(id);
    snprintf(s_name, sizeof(s_name), RB_BLE_NAME_FMT, id);
    Preferences p;
    p.begin(BLE_NVS, true);
    s_enabled = p.getBool("on", true);
    s_nameAlways = p.getBool("nameon", true);   /* shown unless hidden on purpose (see above) */
    p.end();
    ownLoad();                                  /* (Bluetooth off too: `blepin` over USB says what is set) */
    if (!s_enabled || s_started) return;

    s_txq = (uint8_t *)heap_caps_malloc(TXQ_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_txq) return;
    linksInit();

    /* The mode may have started NimBLE already (it scans); init is a no-op then. */
    NimBLEDevice::init(s_name);
    ble_svc_gap_device_name_set(s_name);
    NimBLEDevice::setMTU(247);
    NimBLEDevice::setSecurityAuth(true, true, true);           /* bond, MITM, LE secure connections */
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);   /* the PIN is on our screen */
    NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
    /* paired phones stay known after a host reset, and a full store forgets the phone unused
     * the longest (both above). The next callback is set before ours goes in: the host task
     * may be syncing right now and must never call a half-installed chain. */
    seenLoad();
    if (ble_hs_cfg.sync_cb != hostSync) {
        s_syncNext = ble_hs_cfg.sync_cb;
        ble_hs_cfg.sync_cb = hostSync;
    }
    if (ble_hs_cfg.reset_cb != hostReset) {
        s_resetNext = ble_hs_cfg.reset_cb;
        ble_hs_cfg.reset_cb = hostReset;
    }
    ble_hs_cfg.store_status_cb = storeStatus;

    /* the identity key for the private addresses: the board's own (saved), a new one when no
     * phone is paired, else NimBLE's default (the phones paired before have that one); in before
     * the first advert (init waited for the host's first sync) */
    {
        Preferences k;
        size_t n = 0;
        uint8_t b[16] = {0};
        if (k.begin(BLE_NVS, true)) {
            if (k.isKey("irk")) n = k.getBytes("irk", b, sizeof(b));
            k.end();
        }
        static const uint8_t zero[16] = {0};
        if (n == sizeof(b) && memcmp(b, zero, sizeof(b)) != 0) {
            memcpy(s_irk, b, sizeof(b));
            s_irkOwn = true;
        } else if (NimBLEDevice::getNumBonds() == 0) {
            irkNew();
        }
        memset(b, 0, sizeof(b));
        irkPut();
    }

    s_server = NimBLEDevice::createServer();
    s_server->setCallbacks(new ServerCb());
    s_server->advertiseOnDisconnect(false);   /* onDisconnect's advKeep starts them, when wanted (advWanted) */
    ble_gap_event_listener_register(&s_gapL, gapListen, nullptr);   /* the link log (rb_ble_tick) */
    NimBLEService *svc = s_server->createService(NUS_SERVICE);
    s_tx = svc->createCharacteristic(NUS_TX, NIMBLE_PROPERTY::NOTIFY | NIMBLE_PROPERTY::READ |
                                                  NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::READ_AUTHEN);
    s_tx->setCallbacks(new TxCb());
    NimBLECharacteristic *rx = svc->createCharacteristic(
        NUS_RX, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC |
                    NIMBLE_PROPERTY::WRITE_AUTHEN);
    rx->setCallbacks(new RxCb());
    svc->start();

    /* the name for a pairing window at start: a board with no screen (power it up to pair), or
     * one no phone is paired with yet */
#ifdef BOARD_OUISPY_XIAO
    rb_ble_name_window();
#else
    if (NimBLEDevice::getNumBonds() == 0) rb_ble_name_window();
#endif
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    advPayloads(nameWanted(millis()));
    adv->setMinInterval(ADV_FAST_MIN);       /* 20-30 ms: the phone finds us at once (advKeep slows it while linked) */
    adv->setMaxInterval(ADV_FAST_MAX);
    adv->start();
    s_started = true;
    s_startedSync = true;
    esp_register_shutdown_handler(byeLinks);
#ifdef BOARD_OUISPY_XIAO
    if ((bool)::Serial) ::Serial.printf("[BLE] console up as \"%s\" (Nordic UART; pair with the PIN 123456, or the one set with blepin)\n", s_name);
#else
    if ((bool)::Serial) ::Serial.printf("[BLE] console up as \"%s\" (Nordic UART; pair with the PIN on the screen)\n", s_name);
#endif
}

/* ------------------------------------------------------- phone first */
/* The S3 has one 2.4 GHz radio, and the modes' BLE scans take most of its
 * time (DETECTOR 2/3 of it). While a phone connects, pairs, subscribes and
 * takes its first sync (SYNC_MS after it subscribed), every scan is held off
 * so the link gets the air: connecting is quick and the first status, lists
 * and live rows arrive before the scans go on. Afterwards a mode that scans
 * in rounds restarts its own; one that scanned continuously and stays off is
 * started again (RESUME_MS later, so a mode's own restart wins). */
#define SYNC_MS     5000UL
#define HOLD_MAX_MS 50000UL
#define RESUME_MS   4000UL
static bool s_hold, s_wasScanning;
static uint32_t s_holdEnd, s_held;
static uint32_t s_holdGen, s_holdStops;   /* the scans begun and stopped, just after the hold stopped one */

static bool wantHold(void)
{
    uint32_t now = millis();
    bool hold = false;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link) {
        if (l.h == BLE_HS_CONN_HANDLE_NONE || now - l.at > HOLD_MAX_MS) continue;
        if (!l.secure || !l.sub || now - l.subAt < SYNC_MS) hold = true;
    }
    portEXIT_CRITICAL(&s_linkMux);
    return hold;
}

/* While a phone is linked, a scan on the S3's own radio gets at most 30 % of it (and drops
 * duplicate reports): a mode's 95 % scan with every report starved the link's connection
 * events and ran the host out of buffers, and the phone's feed stalled for 25 s. That cap
 * is now applied where the scan starts, and only to a scan on this radio (rb_scan.cpp):
 * one the C5 runs keeps the mode's own settings. Kept for the modes that call it. */
void rb_ble_scan_cap(NimBLEScan *sc)
{
    (void)sc;
}

extern bool rbmesh_console_line(const char *line) __attribute__((weak));   /* oui_mesh: run a console verb */
/* TALK (recon_shell talk.cpp): an over on this radio, coming in or going out. Its frames are about
 * 10 ms each at the Long Range rate; a scan's window lost them. Held as for a phone connecting. */
extern bool talk_wants_air(void) __attribute__((weak));
/* A firmware update over the mesh (oui_mesh mesh_ota.cpp), going out, coming in or being staged:
 * the same for its chunks and the reports that steer it, as a node parks on the mesh channel while
 * it takes one (on the bench, 2026-12-05: an OUI SPY scanning on its radio heard about one frame in
 * ten of a Recon's beside it). */
extern bool meshOtaBusy() __attribute__((weak));
static bool s_holdTalk, s_holdOta;

static void phoneFirst(void)
{
    if (!NimBLEDevice::getInitialized()) return;
    NimBLEScan *sc = NimBLEDevice::getScan();
    /* scans on the C5 take nothing from this radio: no hold for them */
    bool talk = talk_wants_air && talk_wants_air();
    bool ota = meshOtaBusy && meshOtaBusy();
    bool want = (wantHold() || talk || ota) && !rb_scan_c5();
    if (want) {
        if (!s_hold) {
            s_hold = true;
            s_holdTalk = talk;
            s_holdOta = ota && !talk;
            s_held = 0;
            if ((bool)::Serial)
                ::Serial.println(talk    ? "[BLE] an over on the air: scans held until it is done"
                                 : ota   ? "[BLE] a mesh firmware update on the air: scans held until it is done"
                                         : "[BLE] phone connecting: scans held until it has synced");
        }
        if (sc->isScanning()) {
            sc->stop();
            s_wasScanning = true;
            s_held++;
            s_holdGen = rb_scan_gen();
            s_holdStops = rb_scan_stops();
        }
        return;
    }
    uint32_t now = millis();
    if (s_hold) {
        s_hold = false;
        s_holdEnd = now;
        if ((bool)::Serial)
            ::Serial.printf(s_holdTalk  ? "[BLE] the over done: scans go on (%lu held off)\n"
                            : s_holdOta ? "[BLE] the mesh update done: scans go on (%lu held off)\n"
                                        : "[BLE] phone synced: scans go on (%lu held off)\n",
                            (unsigned long)s_held);
    }
    if (s_wasScanning && now - s_holdEnd >= RESUME_MS) {
        s_wasScanning = false;
        /* a continuous scan that did not come back, if nothing else started or stopped a scan
         * meanwhile: then a mode that went, or one that scans its own way, owns the scans (a
         * scan started again for a mode that had gone had no callback, and NimBLE kept every
         * device it heard) */
        if (!sc->isScanning() && rb_scan_gen() == s_holdGen && rb_scan_stops() == s_holdStops) {
            rb_ble_scan_cap(sc);
            sc->start(0, nullptr, false);
        }
    }
}

bool rb_ble_holding(void) { return s_hold; }

/* ------------------------------------------------------- link speed */
/* Once the phone is paired and subscribed: ask for the 2M PHY, the longest
 * data length (251-byte link packets: one notify per packet, not three) and
 * a 7.5-15 ms connection interval. The phone decides; rb_ble_stats() reports
 * what it agreed to. */
/* The PHY and the data length here; the interval and the supervision timeout come from
 * linkHealth after it (linkSturdy): asked all at once, the connection update met the PHY
 * update in the link layer ("different transaction collision"), was turned away, and the
 * link kept the phone's 30 ms and, worse, its 5 s timeout. One change at a time. */

/* A change is asked only with nothing in flight, and no notification goes out until it is in.
 * Packets the controller held across a PHY, data-length or interval change were never reported
 * sent (no Number of Completed Packets): every change cost the link credits for good (4 of 12
 * lost in the first second of a link, all 12 after a few more), and the controller's own count
 * of its buffers went wrong with them (its assert, emi.c 210 "alloc must after em mapping
 * disable", and the task watchdog restarted the Recon). Holding the lines only from the ask on
 * left the ones already in flight to cross it. So: the console stops, what is in flight finishes
 * (QUIET_MAX_MS at most; what is still out then is lost, lostTrack), the change is asked, and
 * the lines wait for its event (the PHY's, the interval's) or SETTLE_MS. Nothing is lost: they
 * wait in the queue. */
#define SETTLE_MS 2500
#define QUIET_MAX_MS 1500
enum { SETTLE_TIME = 0, SETTLE_UPD, SETTLE_PHY };   /* what ends a hold early (only time: the data length) */
enum { CH_NONE = 0, CH_FAST, CH_STURDY };
static uint32_t s_settleUntil;                   /* notifications wait until then (0: free) */
static uint8_t s_settleEv;                       /* SETTLE_*: the event that ends it */
static uint16_t s_settleH = BLE_HS_CONN_HANDLE_NONE;
static volatile uint8_t s_settleSeen;            /* that event came for that link (gapListen) */
static volatile int s_settleSt;                  /* its status */
static bool s_settleFast;                        /* SETTLE_UPD: the fast interval was asked too */
static uint8_t s_chKind;                         /* CH_*: a change waiting for its link to go quiet */
static uint16_t s_chH = BLE_HS_CONN_HANDLE_NONE;
static bool s_chFast;
static uint32_t s_chSince;

static bool linkWants(const ble_gap_conn_desc &d, bool fast);

/* Set before the ask, so its event cannot come first. */
static void settleHold(uint32_t ms, uint8_t ev, uint16_t h, bool fast = false)
{
    s_settleSeen = SETTLE_TIME;
    s_settleH = h;
    s_settleEv = ev;
    s_settleFast = fast;
    uint32_t until = millis() + ms;
    s_settleUntil = until ? until : 1;
}
static void settleEnd(void)
{
    s_settleUntil = 0;
    s_settleEv = SETTLE_TIME;
}
static bool settling(uint32_t now)
{
    if (!s_settleUntil) return false;
    if ((int32_t)(now - s_settleUntil) >= 0) {
        settleEnd();
        return false;
    }
    if (s_settleEv == SETTLE_TIME || s_settleSeen != s_settleEv) return true;
    if (s_settleEv == SETTLE_UPD && s_settleSt == 0) {   /* an update is in: ours, or one the phone made first */
        ble_gap_conn_desc d;
        if (ble_gap_conn_find(s_settleH, &d) == 0 && linkWants(d, s_settleFast)) {
            s_settleSeen = SETTLE_TIME;              /* not ours: it is still to come */
            return true;
        }
    }
    settleEnd();                                     /* in, or refused (the phone said no) */
    return false;
}
static bool changeFree(void) { return s_chKind == CH_NONE && !s_settleUntil; }
static void changeWant(uint8_t kind, uint16_t h, bool fast)
{
    s_chKind = kind;
    s_chH = h;
    s_chFast = fast;
    s_chSince = millis();
}

/* A link's packets the controller holds (out) and the ones waiting in the host for a credit
 * (txq); -1 both: no such link. */
static void linkOut(uint16_t h, int *out, int *txq)
{
    *out = *txq = -1;
#if !defined(CONFIG_NIMBLE_CPP_IDF)
    if (h == BLE_HS_CONN_HANDLE_NONE) return;
    ble_hs_lock();
    struct ble_hs_conn *conn = ble_hs_conn_find(h);
    if (conn) {
        int n = 0;
        struct os_mbuf_pkthdr *p;
        STAILQ_FOREACH(p, &conn->bhc_tx_q, omp_next) n++;
        *out = conn->bhc_outstanding_pkts;
        *txq = n;
    }
    ble_hs_unlock();
#else
    ble_gap_conn_desc d;
    if (ble_gap_conn_find(h, &d) == 0) *out = *txq = 0;
#endif
}

static void linkFast(uint16_t conn)
{
    settleHold(SETTLE_MS, SETTLE_PHY, conn);
    int dl = ble_gap_set_data_len(conn, 251, 2120);
    int phy = ble_gap_set_prefered_le_phy(conn, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_CODED_ANY);
    if (phy != 0) {
        if (dl == 0) s_settleEv = SETTLE_TIME;    /* the data length alone: no event says it is in */
        else settleEnd();                         /* nothing was asked */
    }
    if ((bool)::Serial) ::Serial.printf("[BLE] link speed asked: data length %d, 2M PHY %d (0 = sent); the interval follows\n", dl, phy);
}

static void linkSturdy(uint16_t h, bool fast);

/* The change waiting (changeWant) goes out once its link is quiet (every tick, linked or still
 * pairing): true while the console must wait (for the quiet, then for the change). */
static bool changeTick(uint32_t now)
{
    if (s_chKind == CH_NONE) return false;
    int out, txq;
    linkOut(s_chH, &out, &txq);
    if (out < 0) {                               /* the link went */
        s_chKind = CH_NONE;
        return false;
    }
    int live = out - (s_chH == s_conn ? s_lost : 0);
    if ((live > 0 || txq > 0) && now - s_chSince < QUIET_MAX_MS) return true;   /* in flight: let it finish */
    uint8_t kind = s_chKind;
    s_chKind = CH_NONE;
    if (live > 0 && (bool)::Serial)
        ::Serial.printf("[BLE] link %u: %d packets still out after %u ms; asking the change anyway\n", s_chH, live, QUIET_MAX_MS);
    if (kind == CH_FAST) linkFast(s_chH);
    else linkSturdy(s_chH, s_chFast);
    return settling(now);
}

void rb_ble_set_fast(bool on)
{
    s_fastWant = on;
    if (on) s_fastDone = false;              /* asked again on the next tick */
}
bool rb_ble_fast(void) { return s_fastWant; }

void rb_ble_stats(rb_ble_stats_t *st)
{
    memset(st, 0, sizeof(*st));
    portENTER_CRITICAL(&s_txMux);
    st->put_total = s_putTotal;
    st->sent_total = s_sentTotal;
    st->queued = txUsed();
    portEXIT_CRITICAL(&s_txMux);
    st->notifies = s_notifies;
    st->stalls = s_stalls;
    st->ticks = s_ticks;
    st->mtu = s_mtu;
    uint16_t c = s_conn;
    if (c == BLE_HS_CONN_HANDLE_NONE) return;
    ble_gap_conn_desc d;
    if (ble_gap_conn_find(c, &d) == 0) {
        st->itvl_us = (uint32_t)d.conn_itvl * 1250u;
        st->latency = d.conn_latency;
    }
    uint8_t tx = 0, rx = 0;
    if (ble_gap_read_le_phy(c, &tx, &rx) == 0) {
        st->tx_phy = tx;
        st->rx_phy = rx;
    }
}

/* -------------------------------------------------------------- link log */
/* Every link event straight from NimBLE's GAP layer (a listener sees them all, whoever
 * owns the connection), noted by the host task and printed by rb_ble_tick: why a link
 * went (a supervision timeout, the phone closing it, ...), what the phone set it to, and
 * when advertising ended. Counted too, for `ble`. */
enum { EV_CONN = 1, EV_DROP, EV_UPD, EV_ENC, EV_ADVEND };
typedef struct {
    uint8_t type;
    uint16_t h;
    int st;                       /* status / reason (BLE_HS_ERR_HCI_BASE + HCI code) */
    uint16_t itvl, lat, tmo;      /* of the link that dropped */
    uint32_t at;
} gapev_t;
#define EV_N 16
static gapev_t s_ev[EV_N];
static uint8_t s_evHead, s_evTail;
static portMUX_TYPE s_evMux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_nConn, s_nDrop, s_nDropTmo, s_nAdvRestart, s_nSlotLeak, s_nUpdAsk;
static int s_lastDrop;
static uint32_t s_lastDropAt;

static void evPush(uint8_t type, uint16_t h, int st, uint16_t itvl = 0, uint16_t lat = 0, uint16_t tmo = 0)
{
    portENTER_CRITICAL(&s_evMux);
    uint8_t next = (s_evHead + 1) % EV_N;
    if (next != s_evTail) {
        s_ev[s_evHead] = {type, h, st, itvl, lat, tmo, millis()};
        s_evHead = next;
    }
    portEXIT_CRITICAL(&s_evMux);
}

static int gapListen(struct ble_gap_event *e, void *)
{
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        evPush(EV_CONN, e->connect.conn_handle, e->connect.status);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        evPush(EV_DROP, e->disconnect.conn.conn_handle, e->disconnect.reason, e->disconnect.conn.conn_itvl,
               e->disconnect.conn.conn_latency, e->disconnect.conn.supervision_timeout);
        switch (e->disconnect.reason) {
        case BLE_HS_ETIMEOUT_HCI: case BLE_HS_EOS: case BLE_HS_ECONTROLLER: case BLE_HS_ENOTSYNCED:
            break;                                /* a host reset ended it: the controller is new already */
        default:
            s_freshWant = true;                   /* the next link gets a fresh controller (freshTick) */
            break;
        }
        break;
    case BLE_GAP_EVENT_CONN_UPDATE:
        evPush(EV_UPD, e->conn_update.conn_handle, e->conn_update.status);
        if (e->conn_update.conn_handle == s_settleH) {
            s_settleSt = e->conn_update.status;
            s_settleSeen = SETTLE_UPD;
        }
        break;
    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
        if (e->phy_updated.conn_handle == s_settleH) s_settleSeen = SETTLE_PHY;
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        encNote(e->enc_change.conn_handle, e->enc_change.status);
        evPush(EV_ENC, e->enc_change.conn_handle, e->enc_change.status);
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        evPush(EV_ADVEND, BLE_HS_CONN_HANDLE_NONE, e->adv_complete.reason);
        break;
    default:
        break;
    }
    return 0;
}

static const char *whyName(int r)
{
    switch (r) {
    case 0: return "ok";
    case BLE_HS_ERR_HCI_BASE + 0x08: return "supervision timeout: the phone went quiet (out of range, or the radio was busy)";
    case BLE_HS_ERR_HCI_BASE + 0x13: return "the phone closed it";
    case BLE_HS_ERR_HCI_BASE + 0x14: return "the phone closed it (low resources)";
    case BLE_HS_ERR_HCI_BASE + 0x15: return "the phone closed it (powering off)";
    case BLE_HS_ERR_HCI_BASE + 0x16: return "the Recon closed it";
    case BLE_HS_ERR_HCI_BASE + 0x22: return "link-layer response timeout";
    case BLE_HS_ERR_HCI_BASE + 0x2A: return "link-layer procedure collision";
    case BLE_HS_ERR_HCI_BASE + 0x3B: return "connection parameters refused";
    case BLE_HS_ERR_HCI_BASE + 0x3D: return "MIC failure (encryption)";
    case BLE_HS_ERR_HCI_BASE + 0x3E: return "failed to establish";
    case BLE_HS_ERR_HCI_BASE + 0x05: return "authentication failure";
    case BLE_HS_ERR_HCI_BASE + 0x06: return "PIN or key missing (the phone kept a pairing the Recon lost)";
    case BLE_HS_EPREEMPTED: return "preempted (a new pairing's privacy entry)";
    case BLE_HS_ETIMEOUT: return "timed out";
    case BLE_HS_ETIMEOUT_HCI: case BLE_HS_EOS: case BLE_HS_ECONTROLLER: case BLE_HS_ENOTSYNCED: return "host reset";
    default: return "?";
    }
}

static void linkLog(void)
{
    for (int k = 0; k < EV_N; k++) {
        gapev_t e;
        portENTER_CRITICAL(&s_evMux);
        bool any = s_evTail != s_evHead;
        if (any) {
            e = s_ev[s_evTail];
            s_evTail = (s_evTail + 1) % EV_N;
        }
        portEXIT_CRITICAL(&s_evMux);
        if (!any) return;
        ble_gap_conn_desc d;
        bool have = e.type != EV_DROP && e.h != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(e.h, &d) == 0;
        switch (e.type) {
        case EV_CONN:
            if (e.st == 0) s_nConn++;
            if ((bool)::Serial) {
                if (have)
                    ::Serial.printf("[BLE] link %u up: interval %.2f ms, latency %u, supervision timeout %u ms\n", e.h,
                                    d.conn_itvl * 1.25f, d.conn_latency, d.supervision_timeout * 10u);
                else ::Serial.printf("[BLE] link %u: connect %s (%d)\n", e.h, whyName(e.st), e.st);
            }
            break;
        case EV_DROP:
            s_nDrop++;
            if (e.st == BLE_HS_ERR_HCI_BASE + 0x08) s_nDropTmo++;
            s_lastDrop = e.st;
            s_lastDropAt = e.at;
            if ((bool)::Serial)
                ::Serial.printf("[BLE] link %u dropped: %s (0x%03x); it was interval %.2f ms, latency %u, timeout %u ms\n",
                                e.h, whyName(e.st), e.st, e.itvl * 1.25f, e.lat, e.tmo * 10u);
            break;
        case EV_UPD:
            if ((bool)::Serial) {
                if (have && e.st == 0)
                    ::Serial.printf("[BLE] link %u now: interval %.2f ms, latency %u, supervision timeout %u ms\n", e.h,
                                    d.conn_itvl * 1.25f, d.conn_latency, d.supervision_timeout * 10u);
                else ::Serial.printf("[BLE] link %u parameter update: %s (%d)\n", e.h, whyName(e.st), e.st);
            }
            break;
        case EV_ENC:
            if (e.st && (bool)::Serial) ::Serial.printf("[BLE] link %u encryption failed: %s (%d)\n", e.h, whyName(e.st), e.st);
            break;
        case EV_ADVEND:
            if ((bool)::Serial) ::Serial.printf("[BLE] advertising ended: %s (%d)\n", whyName(e.st), e.st);
            break;
        }
    }
}

/* A supervision timeout long enough for the shared radio: the S3's one 2.4 GHz radio also
 * hops Wi-Fi channels for the wardrive, runs the mesh (ESP-NOW) and scans, and a phone's
 * default (often 5 s or less) dropped links that were only crowded, right next to it. Asked
 * once per paired link, keeping the interval the phone chose; the phone may say no. */
/* fast: a paired link in fast mode also wants 11.25-15 ms (what Android's high priority
 * asks too); otherwise the phone's interval is kept. Either way a 10 s supervision timeout. */
static bool linkWants(const ble_gap_conn_desc &d, bool fast)
{
    return d.supervision_timeout < SUPV_WANT || (fast && d.conn_itvl > 12);
}

static void linkSturdy(uint16_t h, bool fast)
{
    ble_gap_conn_desc d;
    if (ble_gap_conn_find(h, &d) != 0 || !linkWants(d, fast)) return;
    ble_gap_upd_params p = {};
    p.itvl_min = fast ? 9 : d.conn_itvl;     /* 1.25 ms units: 11.25 ms */
    p.itvl_max = fast ? 12 : d.conn_itvl;    /* 15 ms */
    p.latency = 0;
    p.supervision_timeout = SUPV_WANT;
    settleHold(SETTLE_MS, SETTLE_UPD, h, fast);
    int rc = ble_gap_update_params(h, &p);       /* asked with nothing in flight (changeTick) */
    if (rc != 0) settleEnd();
    s_nUpdAsk++;
    if ((bool)::Serial)
        ::Serial.printf("[BLE] link %u: asked for %s a %u s supervision timeout (was %.2f ms, %u ms): %s\n", h,
                        fast ? "11.25-15 ms and" : "", SUPV_WANT / 100, d.conn_itvl * 1.25f, d.supervision_timeout * 10u,
                        rc == 0 ? "sent" : "refused by the stack");
}

/* The link table and advertising checked against the stack itself, twice a second:
 *  - a slot whose connection the stack no longer has (its disconnect never reached us)
 *    is freed: three such slots and advertising stopped for good;
 *  - advertising goes on again whenever a slot is free and it is not running, whatever
 *    stopped it (NimBLE never restarts it after a new pairing's privacy entry preempts it,
 *    and a restart refused inside a callback is not retried);
 *  - if it cannot be started for 30 s, NimBLE's host is reset and syncs again (what
 *    restarting the Recon used to fix). */
static uint32_t s_healthAt, s_advFailSince;
static uint16_t s_sturdyH[RB_BLE_LINKS] = {BLE_HS_CONN_HANDLE_NONE, BLE_HS_CONN_HANDLE_NONE, BLE_HS_CONN_HANDLE_NONE}; /* asked for, per slot */
static uint8_t s_sturdyTries[RB_BLE_LINKS];
static bool s_sturdyFast[RB_BLE_LINKS];
static uint32_t s_sturdyAt[RB_BLE_LINKS];
extern "C" void ble_hs_sched_reset(int reason);

static void linkHealth(uint32_t now)
{
    if (now - s_healthAt < 500) return;
    s_healthAt = now;
    if (!NimBLEDevice::getInitialized()) return;

    uint16_t hs[RB_BLE_LINKS], gone[RB_BLE_LINKS];
    int n = 0, nGone = 0;
    portENTER_CRITICAL(&s_linkMux);
    for (int i = 0; i < RB_BLE_LINKS; i++) hs[i] = s_link[i].h;
    portEXIT_CRITICAL(&s_linkMux);
    for (int i = 0; i < RB_BLE_LINKS; i++) {
        if (hs[i] == BLE_HS_CONN_HANDLE_NONE) continue;
        n++;
        ble_gap_conn_desc d;
        if (ble_gap_conn_find(hs[i], &d) != 0) {
            gone[nGone++] = hs[i];
            continue;
        }
        /* the sturdy timeout from the moment the link is up, not once it is paired: the
         * phone's 5 s let new links die while they were still being set up. Asked again
         * (up to 3 times, a second and a half apart) when the phone or the stack says no:
         * an ask that meets the phone's own start-up procedures can be turned away. */
        bool fast = s_fastWant && s_link[i].secure;   /* paired: the fast interval too */
        if (s_sturdyH[i] != hs[i] || s_sturdyFast[i] != fast) {   /* a new link, or it just paired */
            s_sturdyH[i] = hs[i];
            s_sturdyFast[i] = fast;
            s_sturdyTries[i] = 0;
            s_sturdyAt[i] = 0;
        }
        if (linkWants(d, fast) && s_sturdyTries[i] < 4 && (!s_sturdyAt[i] || now - s_sturdyAt[i] > 1500) &&
            (!fast || hs[i] != s_conn || s_fastDone) && changeFree()) {   /* after linkFast's PHY / length, one at a time */
            s_sturdyTries[i]++;
            s_sturdyAt[i] = now ? now : 1;
            changeWant(CH_STURDY, hs[i], fast);
        }
    }
    if (nGone) {
        portENTER_CRITICAL(&s_linkMux);
        for (int k = 0; k < nGone; k++)
            for (auto &l : s_link)
                if (l.h == gone[k]) l.h = BLE_HS_CONN_HANDLE_NONE;
        portEXIT_CRITICAL(&s_linkMux);
        s_nSlotLeak += nGone;
        linkPick();
        if ((bool)::Serial) ::Serial.printf("[BLE] %d link slot(s) held a connection the stack no longer has: freed\n", nGone);
    }

    if (!advWanted() || ble_gap_adv_active()) {
        s_advFailSince = 0;
        return;
    }
    if (NimBLEDevice::startAdvertising() && ble_gap_adv_active()) {
        s_nAdvRestart++;
        s_advFailSince = 0;
        if ((bool)::Serial) ::Serial.println("[BLE] advertising had stopped with a slot free: on again");
        return;
    }
    if (!s_advFailSince) s_advFailSince = now ? now : 1;
    else if (now - s_advFailSince > 30000UL) {
        s_advFailSince = 0;
        if ((bool)::Serial) ::Serial.println("[BLE] advertising will not start: resetting the Bluetooth host");
        ble_hs_sched_reset(BLE_HS_ECONTROLLER);
    }
}

/* The controller's free ACL buffers (credits), and for the console's link the packets the
 * controller holds and the ones waiting in the host for a credit. -1: no link. */
static void aclDiag(int *avail, int *out, int *txq)
{
    *avail = -1;
#if !defined(CONFIG_NIMBLE_CPP_IDF)
    *avail = ble_hs_hci_avail_pkts;
#endif
    linkOut(s_conn, out, txq);
}

static void advAddr(char *out, size_t n);

const char *rb_ble_diag(void)
{
    static char out[900];
    int acl, aout, atxq;
    aclDiag(&acl, &aout, &atxq);
    uint32_t ago = s_lastDropAt ? (millis() - s_lastDropAt) / 1000 : 0;
    /* the address: "air" public or private, "addr" the one now, "irk" whose key the private ones
     * come from (own, nimble's default, or stale: NimBLE's differs from what it should be) */
    const uint8_t *cur = nullptr;
    ble_hs_pvcy_our_irk(&cur);
    const char *irk = !cur ? "?"
                      : memcmp(cur, s_irkOwn ? s_irk : ble_hs_pvcy_default_irk, 16) != 0 ? "stale"
                      : s_irkOwn ? "own" : "nimble";
    char addr[18];
    if (s_started) advAddr(addr, sizeof(addr));
    else addr[0] = 0;
    int head = snprintf(out, sizeof(out), "BLEDIAG {\"air\":\"%s\",\"addr\":\"%s\",\"irk\":\"%s\",\"irkrc\":%d,",
                        s_ownType == BLE_OWN_ADDR_PUBLIC ? "public" : "private", addr, irk, s_irkRc);
    if (head < 0 || head >= (int)sizeof(out)) head = 0;
    snprintf(out + head, sizeof(out) - head,
             "%s\"adv\":%d,\"conns\":%lu,\"drops\":%lu,\"tmo\":%lu,\"last\":\"0x%03x\",\"ago\":%lu,"
             "\"advfix\":%lu,\"leaks\":%lu,\"upd\":%lu,\"mbuf\":%d,\"mbufs\":%d,\"nombuf\":%lu,\"stall\":%lu,"
             "\"notif\":%lu,\"heap\":%u,\"big\":%u,\"hmin\":%u,\"bonds\":%d,\"bondmax\":%d,\"rl\":%u,\"rpa\":%d,"
             "\"hreset\":%lu,\"keyfail\":%lu,\"evict\":%lu,\"acl\":%d,\"out\":%d,\"txq\":%d,\"wedge\":%lu,\"lost\":%d,"
             "\"lostn\":%lu,\"fresh\":%lu,\"capped\":%lu%s}",
             head ? "" : "BLEDIAG {",
             s_started && ble_gap_adv_active() ? 1 : 0, (unsigned long)s_nConn, (unsigned long)s_nDrop,
             (unsigned long)s_nDropTmo, s_lastDrop, (unsigned long)ago, (unsigned long)s_nAdvRestart,
             (unsigned long)s_nSlotLeak, (unsigned long)s_nUpdAsk, os_msys_num_free(), os_msys_count(),
             (unsigned long)s_noMbuf, (unsigned long)s_stalls, (unsigned long)s_notifies,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), s_started ? NimBLEDevice::getNumBonds() : 0,
             BOND_MAX, (unsigned)s_rlSize, s_rpaRc, (unsigned long)s_nHostReset, (unsigned long)s_nKeyFail,
             (unsigned long)s_nEvict, acl, aout, atxq, (unsigned long)s_nWedge, s_lost, (unsigned long)s_nLost,
             (unsigned long)s_nFresh, (unsigned long)s_nCapped, rb_scan_diag());
    return out;
}

/* irkApply from the loop: a scan on this radio and the adverts stop around it (the scan comes
 * back as after a phone's connect, phoneFirst); refused, the tick tries again (2 s). */
static void irkPut(void)
{
    if (!ble_hs_synced()) return;              /* the next sync puts it in (hostSync) */
    s_irkTryAt = millis();
    NimBLEScan *sc = NimBLEDevice::getScan();
    if (sc && rb_scan_local() && sc->isScanning()) {
        sc->stop();
        s_wasScanning = true;
        s_holdEnd = millis();
    }
    bool advOn = ble_gap_adv_active();
    if (advOn) NimBLEDevice::getAdvertising()->stop();
    irkApply();
    if (advOn) NimBLEDevice::startAdvertising();
}

/* The address the adverts come from now (the private one is the controller's: asked for it) */
static void advAddr(char *out, size_t n)
{
    out[0] = 0;
    uint8_t a[6];
    if (s_ownType == BLE_OWN_ADDR_PUBLIC) {
        if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, a, nullptr) != 0) return;
    } else {
        uint8_t q[7] = {0};                    /* the entry for undirected adverts: peer 00:00:00:00:00:00 */
        if (!ble_hs_synced() ||
            ble_hs_hci_cmd_tx(BLE_HCI_OP(BLE_HCI_OGF_LE, BLE_HCI_OCF_LE_RD_LOCAL_RESOLV_ADDR), q, sizeof(q), a, sizeof(a)) != 0)
            return;
    }
    snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

/* A paired phone's private address went unrecognised (the key failure came from one): switch
 * address resolution on again, whatever turned it off. The controller refuses the command
 * while it advertises or scans, so both pause for it (the scan comes back like after a
 * phone's connect, phoneFirst); refused anyway (a mode's scan back at once), it is tried
 * again each second for 10 s. Asked once a minute at most (rb_ble_tick). */
static bool s_rpaFixWant;
static uint32_t s_rpaFixWantAt, s_rpaFixAt, s_rpaFixTryAt;

static void rpaFix(uint32_t now)
{
    if (!s_rpaFixWant || (s_rpaFixTryAt && now - s_rpaFixTryAt < 1000UL)) return;
    if (now - s_rpaFixWantAt > 10000UL) {
        s_rpaFixWant = false;
        if ((bool)::Serial) ::Serial.printf("[BLE] address resolution could not be switched on again (%d)\n", s_rpaRc);
        return;
    }
    s_rpaFixTryAt = now ? now : 1;
    if (!ble_hs_synced()) return;
    NimBLEScan *sc = NimBLEDevice::getScan();
    if (sc && rb_scan_local() && sc->isScanning()) {   /* a scan on the C5 is no bar to the command */
        sc->stop();
        s_wasScanning = true;
        s_holdEnd = now;
    }
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    bool advOn = ble_gap_adv_active();
    if (advOn) adv->stop();
    uint8_t on = 1;
    int rc = ble_hs_hci_cmd_tx(BLE_HCI_OP(BLE_HCI_OGF_LE, BLE_HCI_OCF_LE_SET_ADDR_RES_EN), &on, 1, nullptr, 0);
    s_rpaRc = rc;
    if (advOn || advWanted()) NimBLEDevice::startAdvertising();
    if (rc != 0) return;                       /* again in a second */
    s_rpaFixWant = false;
    if ((bool)::Serial) ::Serial.println("[BLE] a paired phone was not recognised: address resolution switched on again");
}

/* ------------------------------------------------------------------ tick */
/* The controller's send path wedged. After the radio joins a Wi-Fi network (the map's tile
 * bursts) the ESP32-S3's controller can stop finishing packets: it holds all its ACL
 * buffers and sends none, every later link wedges the same way within a second, and the
 * link stays up meanwhile (empty packets keep it alive, so neither side's supervision
 * timeout fires): the phone sees a connected Recon that says nothing. A link drop does not
 * clear it, only a controller reset does. No credit back and nothing sent for 5 s while
 * linked: reset (the phone reconnects within seconds). */
#define WEDGE_MS 5000
static uint32_t s_wedgeAt, s_wedgeNotif;
static bool s_resetWant;
static const char *s_resetWhy = "";

void rb_ble_reset(const char *why)
{
    s_resetWhy = why ? why : "";
    s_resetWant = true;                  /* done by rb_ble_tick, in the loop */
}

void rb_ble_radio_used(void)
{
    if (!s_started || linkCount(false) > 0) return;   /* linked: the wedge check watches */
    rb_ble_reset("the radio was lent to Wi-Fi with no phone linked");
}

/* A controller reset with advertising off first: one that met a phone's connect asserted
 * inside the controller ("alloc must after em mapping disable", emi.c 210) and the task
 * watchdog rebooted the Recon. Never twice in 30 s. */
static uint32_t s_lastResetAt;

static bool resetNow(uint32_t now)
{
    if (s_lastResetAt && now - s_lastResetAt < 30000UL) return false;
    s_lastResetAt = now ? now : 1;
    if (ble_gap_adv_active()) NimBLEDevice::getAdvertising()->stop();
    ble_hs_sched_reset(BLE_HS_ECONTROLLER);
    return true;
}

static void wedgeCheck(uint32_t now)
{
    if (s_resetWant) {
        s_resetWant = false;
        s_wedgeAt = 0;
        bool done = resetNow(now);
        if ((bool)::Serial) ::Serial.printf("[BLE] resetting the Bluetooth controller: %s%s\n", s_resetWhy, done ? "" : " (not now: one was just done)");
        return;
    }
    int avail, out, txq;
    aclDiag(&avail, &out, &txq);
    if (avail != 0 || out <= 0 || s_notifies != s_wedgeNotif) {   /* credits back or something sent */
        s_wedgeAt = 0;
        s_wedgeNotif = s_notifies;
        return;
    }
    if (!s_wedgeAt) { s_wedgeAt = now ? now : 1; return; }
    if (now - s_wedgeAt < WEDGE_MS) return;
    s_wedgeAt = 0;
    s_nWedge++;
    bool done = resetNow(now);
    if ((bool)::Serial)
        ::Serial.printf("[BLE] the controller has held all its packets for %u s and sent none (%d out, %d waiting): %s\n",
                        WEDGE_MS / 1000, out, txq, done ? "resetting it, the phone reconnects" : "a reset was just done, waiting");
}

/* Credits found lost: the console's link has packets out, the count unchanged and nothing sent
 * for LOST_AFTER_MS (the console had nothing to send, or was held: at INFLIGHT_MAX, or for a
 * change). The ESP32-S3's controller loses some completions (above, and at some of the phone's
 * own changes). They are counted, never given back: taking them back (as up to 0.2.322) let the
 * stack send into buffers the controller may still have held, which is the very assert above.
 * The limit on what is in flight counts only the live ones, so a link with lost credits keeps
 * its speed; with all 12 gone the wedge check restarts it, and every link's end restarts the
 * controller (freshTick). Fewer out later (the phone was only slow) count fewer lost. */
#define LOST_AFTER_MS 1500

static void lostTrack(uint32_t now, int out)
{
    if (out < 0) {
        s_lost = 0;
        s_lostOut = -1;
        return;
    }
    if (s_lost > out) s_lost = out;
    if (out != s_lostOut || s_notifies != s_lostNotif) {
        s_lostOut = out;
        s_lostNotif = s_notifies;
        s_lostSince = now;
        return;
    }
    if (out <= s_lost || now - s_lostSince < LOST_AFTER_MS) return;
    s_nLost += (uint32_t)(out - s_lost);
    if ((bool)::Serial)
        ::Serial.printf("[BLE] %d sent packets never reported done (the controller lost them): counted lost, %lu so far\n",
                        out - s_lost, (unsigned long)s_nLost);
    s_lost = out;
}

/* A link ended: the controller restarts before the next one. NimBLE counts a link's packets in
 * flight as free the moment it ends (as the standard says), whether or not the controller has
 * them back, and lost ones too; the next link's first burst (the status sent at pairing) then met
 * a buffer still in use, the controller asserted (emi.c 210) and the task watchdog restarted the
 * Recon: 8 of the 29 such crashes on record had that status as the last line out. A restart with
 * no link takes a moment and nobody sees it. Advertising stays off from the link's end until the
 * host syncs again (advWanted; NimBLE starts it then): a restart that met a phone's connect
 * asserted the same way. */
static void freshTick(uint32_t now)
{
    if (s_freshDone) {
        s_freshDone = false;
        if ((bool)::Serial)
            ::Serial.printf("[BLE] link ended: the controller restarted clean for the next one (%lu ms, %lu so far)\n",
                            (unsigned long)(now - s_freshAt), (unsigned long)s_nFresh);
    }
    if (s_freshOn) {
        if (now - s_freshAt > 5000UL) {          /* no sync: advertising may try again (linkHealth) */
            s_freshOn = false;
            if ((bool)::Serial) ::Serial.println("[BLE] the controller's restart did not finish in 5 s: advertising again anyway");
        }
        return;
    }
    if (!s_freshWant || linkCount(false) > 0 || !ble_hs_synced()) return;
    s_freshWant = false;
    if (ble_gap_adv_active()) NimBLEDevice::getAdvertising()->stop();
    s_freshAt = now ? now : 1;
    s_freshOn = true;
    s_nFresh++;
    ble_hs_sched_reset(BLE_HS_ECONTROLLER);
}

void rb_ble_tick(void)
{
    if (!s_started) return;
    uint32_t now = millis();
    linkLog();
    wedgeCheck(now);
    linkHealth(now);
    freshTick(now);
    int avail, out, txq;
    aclDiag(&avail, &out, &txq);
    lostTrack(now, out);
    changeTick(now);                             /* a change waiting: asked once its link is quiet */
    rpaFix(now);
    static uint8_t irkTries;
    if (s_irkRetry && irkTries < 10 && now - s_irkTryAt > 2000UL) {   /* (refused: a scan or an advert in the way) */
        irkTries++;
        irkPut();
    }
    if (s_irkLog) {
        s_irkLog = false;
        if (s_irkRc == 0) irkTries = 0;
        if ((bool)::Serial) {
            if (s_irkRc == 0)
                ::Serial.printf("[BLE] private addresses from %s, a new one every %d minutes (the public one only while the name shows)\n",
                                s_irkOwn ? "the board's own key" : "NimBLE's default key (the phones paired before have it: forget them and pair again for the board's own)",
                                RPA_SECS / 60);
            else if (irkTries < 10)
                ::Serial.printf("[BLE] the controller refused the address key (%d): again in 2 s\n", s_irkRc);
            else
                ::Serial.printf("[BLE] the controller refused the address key (%d) 10 times: it stays as it is until the next start\n", s_irkRc);
        }
    }
    rb_scan_tick();                  /* the scans' hand-overs between the C5 and the S3 (rb_scan.cpp) */

    /* the name in the air, with its window: changed only while nothing is linked (a link stops
     * the adverts, and the controller is left alone meanwhile) */
    bool named = nameWanted(now);
    if (!named && s_nameUntil) s_nameUntil = 0;
    if (named != s_nameShown && linkCount(false) == 0 && ble_hs_synced()) {
        advPayloads(named);
        if ((bool)::Serial) ::Serial.printf("[BLE] name %s\n", named ? "shown (pairing window)" : "hidden");
    }

    if (s_hostResetNew) {
        s_hostResetNew = false;
        if ((bool)::Serial)
            ::Serial.printf("[BLE] the Bluetooth host reset itself (%s, %d): it resyncs, paired phones stay known\n",
                            whyName(s_hostResetWhy), s_hostResetWhy);
    }
    if (s_rpaNew) {
        s_rpaNew = false;
        if ((bool)::Serial)
            ::Serial.printf("[BLE] host synced: address resolution on (%s, %d), the radio recognises %u, %d of %d pairings kept\n",
                            s_rpaRc == 0 ? "ok" : "refused", s_rpaRc, (unsigned)s_rlSize, NimBLEDevice::getNumBonds(), BOND_MAX);
    }
    static uint32_t rlTry;
    if (!s_rlSize && ble_hs_synced() && (!rlTry || now - rlTry > 5000UL)) {   /* the first sync came before hostSync */
        rlTry = now ? now : 1;
        rlRead();
    }
    if (s_evictNew) {
        s_evictNew = false;
        ble_addr_t a = s_evicted;
        if ((bool)::Serial)
            ::Serial.printf("[BLE] pairings full: forgot %02X:%02X:%02X:%02X:%02X:%02X, the phone unused the longest\n", a.val[5],
                            a.val[4], a.val[3], a.val[2], a.val[1], a.val[0]);
    }
    if (s_seenDirty) {
        seen_t copy[BOND_MAX];
        portENTER_CRITICAL(&s_seenMux);
        s_seenDirty = false;
        memcpy(copy, s_seen, sizeof(copy));
        portEXIT_CRITICAL(&s_seenMux);
        Preferences p;
        if (p.begin(BLE_NVS, false)) {
            p.putBytes("seen", copy, sizeof(copy));
            p.end();
        }
    }

    if (s_pinNew) {
        s_pinNew = false;
        shell_beep(RB_NOTICE(3600, 1800), 60);   /* by the Recon piezo's 4 kHz (rb_buzz.h) */
#ifdef BOARD_OUISPY_XIAO
        /* no screen: the phone asks for the board's PIN, 123456 unless its owner set one */
        if ((bool)::Serial)
            ::Serial.println(rb_ble_own_pin_held() ? "[BLE] pairing refused: too many wrong PINs; set the PIN again (blepin) or restart the board"
                                                   : "[BLE] pairing: enter the board's PIN (123456 unless it was changed with blepin)");
#else
        if ((bool)::Serial)
            ::Serial.println(s_pinMine ? "[BLE] pairing: enter the PIN set on this Recon" : "[BLE] pairing: enter the PIN shown on the Recon's screen");
#endif
    }
    /* The PIN's age from the time now, not the tick's start: the host task (the other core) sets
     * s_pinAt when a phone asks, and when that fell after this tick's `now`, now - s_pinAt wrapped
     * to ~49 days: the PIN was taken down the moment it was made and never reached the screen,
     * every try (2026-12-07: a beep, endless pairing requests, no PIN to be seen). */
    uint32_t tPin = millis(), pinAt, pin;
    portENTER_CRITICAL(&s_pinMux);                /* read and timed out together: a PIN the host task */
    pinAt = s_pinAt;                              /* makes in between is never the one taken down */
    uint32_t pinAge = (int32_t)(tPin - pinAt) < 0 ? 0 : tPin - pinAt;
    if (s_pin && pinAge > PIN_SHOW_MS) s_pin = 0;
    pin = s_pin && s_pinMine ? UI_PIN_OWN : s_pin;
    portEXIT_CRITICAL(&s_pinMux);
#ifndef BOARD_OUISPY_XIAO
    /* The PIN in a big box in the middle of the screen, over whatever app is
     * up, until paired, failed or timed out. It is an overlay (ui_kit.h): the
     * shell composites it into every panel write, so FPV frames never paint
     * over it, and it is drawn again only when the seconds left change; when
     * it goes, what is under it comes back. */
    if (pin && pinAge <= PIN_SHOW_MS) ui_pin_box(pin, (unsigned)((PIN_SHOW_MS - pinAge) / 1000));
    else ui_pin_box_hide();
#endif
    /* A link that never paired holds a slot: let it go after the timeout. */
    uint16_t late[RB_BLE_LINKS];
    int nLate = 0;
    portENTER_CRITICAL(&s_linkMux);
    for (auto &l : s_link)
        if (l.h != BLE_HS_CONN_HANDLE_NONE && !l.secure && (int32_t)(now - l.at) > (int32_t)PAIR_TIMEOUT_MS) {   /* (a link made after `now`: not late) */
            l.at = now;                                /* once per timeout */
            late[nLate++] = l.h;
        }
    portEXIT_CRITICAL(&s_linkMux);
    for (int i = 0; i < nLate; i++) {
        s_server->disconnect(late[i]);
        if ((bool)::Serial) ::Serial.println("[BLE] unpaired connection dropped");
    }
    if (s_replacedNew) {
        s_replacedNew = false;
        if ((bool)::Serial) ::Serial.println("[BLE] phone reconnected: its old link dropped");
    }
    if (s_pairedNew) {
        s_pairedNew = false;
        /* said to the one who just typed the PIN. A phone coming back, at the start above all, only shows on
         * the bar (the user, 2026-12-12: "if blutooth is already connected, we dont' need the green popup"). */
        if (s_pairedPin) shell_toast("BLE PAIRED", C_GREEN, 3000);
        s_pairedPin = false;
        if ((bool)::Serial) ::Serial.println("[BLE] phone paired and encrypted");
        /* say something at once: the app counts the link up only once a line arrives, so it
         * is up the moment it is secure rather than at the next status (seconds later) */
        if (rbmesh_console_line) rbmesh_console_line("status");
    }
    if (s_lostNew) {
        s_lostNew = false;
        if ((bool)::Serial) ::Serial.println("[BLE] a link went before it was secured (lost, not a pairing problem): the phone reconnects");
    }
    if (s_failNew) {
        s_failNew = false;
        /* a phone's keys refused, from a private address, with phones paired: most likely one
         * of them, not recognised. The first time in a minute the Recon mends that and the phone
         * reconnects by itself; only a second refusal means it really lost this phone. */
        if (s_keyFailNew && s_keyFailRpa && NimBLEDevice::getNumBonds() > 0 && (!s_rpaFixAt || now - s_rpaFixAt > 60000UL)) {
            s_rpaFixWant = true;
            s_rpaFixWantAt = now;
            s_rpaFixAt = now ? now : 1;
            s_rpaFixTryAt = 0;
            shell_toast("RECOGNISING THE PHONE: IT RECONNECTS", C_YELLOW, 4000);
            if ((bool)::Serial) ::Serial.println("[BLE] a phone's keys were refused from a private address: re-arming address resolution");
        } else if (s_keyFailNew) {
            shell_toast("PAIRING FAILED: FORGET THE RECON ON THE PHONE", C_RED, 6000);
            if ((bool)::Serial) ::Serial.println("[BLE] pairing failed: the phone has keys the Recon does not (forget the Recon on the phone)");
        } else {
            /* while the PIN is up it stays the same for the phone's next try: the PIN screen alone,
             * no red banner with it (one thing on the screen, the user's: no layers) */
            if (!s_pin) shell_toast("PAIRING FAILED: CONNECT AGAIN", C_RED, 4000);
            if ((bool)::Serial) ::Serial.println("[BLE] pairing failed (wrong or no PIN): link dropped, connect again");
        }
    }

    phoneFirst();
    if (!rb_ble_ready()) return;
    s_ticks++;
    if (s_fastWant && !s_fastDone && changeFree()) {
        s_fastDone = true;
        changeWant(CH_FAST, s_conn, true);
    }
    if (s_chKind != CH_NONE) return;             /* a change: what is in flight finishes, then it is asked */
    if (settling(now)) return;                   /* the link's settings are changing: the lines wait */
    int inflight = (out > s_lost ? out - s_lost : 0) + (txq > 0 ? txq : 0);
    uint16_t conn = s_conn, chunk = s_mtu > 3 ? s_mtu - 3 : 20;
    if (chunk > 244) chunk = 244;
    uint16_t handle = s_tx->getHandle();
    static uint8_t buf[244];
    bool blocked = false;
    for (int sent = 0; sent < 48; sent++) {
        portENTER_CRITICAL(&s_txMux);
        size_t used = txUsed(), n = used < chunk ? used : chunk;
        for (size_t i = 0; i < n; i++) buf[i] = s_txq[(s_txTail + i) % TXQ_SIZE];
        portEXIT_CRITICAL(&s_txMux);
        if (!n) break;
        if (inflight >= INFLIGHT_MAX) {                   /* the controller holds enough: next pass */
            s_nCapped++;
            blocked = sent == 0;
            break;
        }
        if (os_msys_num_free() <= MBUF_KEEP) {           /* the rest are the stack's: next pass */
            s_noMbuf++;
            blocked = sent == 0;
            break;
        }
        os_mbuf *om = ble_hs_mbuf_from_flat(buf, n);
        if (!om) {                                        /* pool empty: next pass */
            s_noMbuf++;
            blocked = sent == 0;
            break;
        }
        if (ble_gattc_notify_custom(conn, handle, om) != 0) {   /* om is freed either way */
            s_stalls++;
            blocked = sent == 0;
            break;
        }
        portENTER_CRITICAL(&s_txMux);
        if (txUsed() >= n) {
            s_txTail = (s_txTail + n) % TXQ_SIZE;
            s_sentTotal += n;
        }
        portEXIT_CRITICAL(&s_txMux);
        s_notifies++;
        inflight++;
    }
    /* nothing at all could go out for 3 s: say so once, with the stack's buffers */
    if (!blocked) s_txBlockedAt = 0;
    else if (!s_txBlockedAt) s_txBlockedAt = now ? now : 1;
    else if (now - s_txBlockedAt > 3000UL && !s_txBlockedSaid) {
        s_txBlockedSaid = true;
        if ((bool)::Serial)
            ::Serial.printf("[BLE] nothing can go to the phone for 3 s: %d of %d stack buffers free, %u bytes waiting\n",
                            os_msys_num_free(), os_msys_count(), (unsigned)txUsed());
    }
    if (!s_txBlockedAt) s_txBlockedSaid = false;
}
