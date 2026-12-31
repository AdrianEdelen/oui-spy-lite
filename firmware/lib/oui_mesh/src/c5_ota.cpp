// Firmware updates for the Recon board's C5 over the display link. See c5_ota.h.
#include "c5_ota.h"
#include "shell.h"
#include "link_proto.h"
#include "link_ota.h"
#include "c5_slots.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console (true if either listens) */
#include "ms_time.h"


enum { C5_IDLE, C5_BEGIN, C5_SEND, C5_END, C5_DONE, C5_FAIL };
static const char* const C5_STATE[] = { "idle", "erasing", "sending", "verifying", "done", "failed" };

static uint8_t st = C5_IDLE;
static uint8_t* img = nullptr;
static uint32_t imgSize, acked;
static uint8_t imgSha[32];
static uint32_t startAt, reqAt, reportAt;
static uint16_t tries;
static char errText[80];

// The last answer from the C5 (shell loop: the link packet hook and the tick
// run in the same loop, one after the other).
static bool ackFresh;
static uint8_t ackReq, ackStatus;
static uint32_t ackNext;

// What the C5 runs (its STATUS text) and when it last said so.
static char c5Status[LINK_PAYLOAD_MAX + 1];
static char c5Slot2[LINK_PAYLOAD_MAX + 1];   // {"s2":{...}}: a third slot's own packet
static uint32_t statusAt, slot2At, queryAt;
static uint8_t target;                       // BEGIN's slot + 1 (0: the spare, as before)

static bool printWanted;

// The status with the third slot merged in (c5_slots.h). The third slot's packet comes right
// after the first, so for a moment only the first is in: its last copy stands in. What a slot
// holds changes only with an update (each forgets it: c5OtaStart and the update's end) or a
// computer flashing the C5 (which restarts it: the next answer brings both packets). Without
// it the SDR, asking in that moment, found no ESP-SDR on the C5 ("not installed").
static void merged(char* out, size_t n) {
    c5_status_merge(out, n, c5Status, slot2At ? c5Slot2 : nullptr);
}

// A slot switch (c5_ota.h): BOOT again until the C5 answers it.
#define BOOT_RESEND_MS 600
#define BOOT_TRIES     8
#define BOOT_DEAF_MS   500      // status answers this soon after the C5 confirmed a switch are the old image's
#define END_DEAF_MS    800      // ...and after it confirmed an update (it restarts 500 ms after that answer)
#define QUICK_MS       700      // the new image asked what it runs this often...
#define QUICK_FOR_MS   12000    // ...for this long after the switch
static int8_t bootWant = -1;    // the slot asked for, -1 none
static uint8_t bootTries;
static uint32_t bootSentAt;
static int8_t bootDoneSlot = -1;
static uint32_t bootDoneAt;
static uint32_t endDoneAt;
static char bootErr[64];
static uint32_t quickUntil, quickAt;

// BOOT goes only to an image that has answered since it started and is not on trial ("pend":1).
// A C5 image from before 2026-12-08 confirmed itself after the packets that woke it were handled:
// a BOOT among them made it confirm the switch's otadata entry instead of its own, and the C5 came
// back in ESP-SDR after every restart (link_ota.h, c5_slots.h). Not heard since it started (or
// since a BOOT that went unanswered: the C5 may have switched anyway), or on trial: asked first,
// BOOT on its answer. An image with today's receiver is confirmed by that question itself.
static uint32_t heardAt;            // its last status since it started, 0 none
static int8_t heardPend = -1;
static bool bootHeld;               // the last try asked instead of booting
static bool bootGo;                 // that question answered by an image not on trial: BOOT at the next tick

static void bootSend() {
    bootSentAt = millis();
    bootHeld = !heardAt || heardPend == 1;
    if (bootHeld) shell_link_send(LINK_T_OTA, LINK_OTA_QUERY, 0, nullptr, 0);
    else shell_link_send(LINK_T_OTA, LINK_OTA_BOOT, (uint8_t)bootWant, nullptr, 0);
}

static void bootStart(uint8_t slot) {
    if (bootWant >= 0 && !bootHeld) heardAt = 0;   // a BOOT still unanswered: what runs is unknown
    bootWant = (int8_t)slot;
    bootTries = 1;
    bootErr[0] = 0;
    bootGo = false;
    bootSend();
}

static void bootTick(uint32_t now) {
    if (bootWant < 0) return;
    if (bootGo) {
        bootGo = false;
        bootSend();
        return;
    }
    if (now - bootSentAt < BOOT_RESEND_MS) return;
    if (bootTries >= BOOT_TRIES) {
        snprintf(bootErr, sizeof(bootErr), bootHeld ? "no answer before BOOT %d" : "no answer to BOOT %d", bootWant);
        if (Serial) Serial.printf("ERR c5boot: the C5 did not answer %s %d (%u tries)\n", bootHeld ? "before BOOT" : "BOOT",
                                  bootWant, (unsigned)bootTries);
        if (!bootHeld) heardAt = 0;
        bootWant = -1;
        return;
    }
    bootTries++;
    bootSend();
}

// Which slot an update goes into (c5_slots.h): BEGIN's b, or 0xFF for nowhere safe.
static uint8_t slotFor(const uint8_t* buf, uint32_t size) {
    char txt[C5_STATUS_MAX];
    merged(txt, sizeof(txt));
    int t = c5_slot_for(statusAt ? txt : "", c5_image_kind(buf, size));
    return t < 0 ? 0xFF : (uint8_t)t;
}

static void report(const char* state) {
    if (!Serial) return;
    uint32_t secs = (millis() - startAt) / 1000;
    uint32_t done = st == C5_DONE ? imgSize : acked;
    uint32_t pct = imgSize ? (uint32_t)((uint64_t)done * 100 / imgSize) : 0;
    uint32_t kbps = secs ? (done * 8 / 1000) / secs : 0;
    Serial.printf("C5OTA {\"state\":\"%s\",\"pct\":%u,\"bytes\":%u,\"size\":%u,\"kbps\":%u,\"err\":\"%s\"}\n",
                  state, pct, done, imgSize, kbps, errText);
}

static void release() {
    if (img) { free(img); img = nullptr; }
}

static void fail(const char* why) {
    strlcpy(errText, why, sizeof(errText));
    st = C5_FAIL;
    shell_link_send(LINK_T_OTA, LINK_OTA_ABORT, 0, nullptr, 0);
    release();
    report("failed");
    queryAt = millis() + 1000;
}

static void sendBegin() {
    uint8_t p[36];
    link_ota_put32(p, imgSize);
    memcpy(p + 4, imgSha, 32);
    shell_link_send(LINK_T_OTA, LINK_OTA_BEGIN, target, p, sizeof(p));
    reqAt = millis();
}

// One block from `acked`; the C5 answers once it is in its flash.
static void sendBlock() {
    uint32_t end = acked + LINK_OTA_BLOCK;
    if (end > imgSize) end = imgSize;
    uint8_t p[4 + LINK_OTA_DATA];
    for (uint32_t off = acked; off < end; ) {
        uint32_t n = end - off < (uint32_t)LINK_OTA_DATA ? end - off : (uint32_t)LINK_OTA_DATA;
        link_ota_put32(p, off);
        memcpy(p + 4, img + off, n);
        shell_link_send(LINK_T_OTA, LINK_OTA_DATA_PKT, 0, p, (int)(4 + n));
        off += n;
    }
    reqAt = millis();
}

static void sendEnd() {
    shell_link_send(LINK_T_OTA, LINK_OTA_END, 0, nullptr, 0);
    reqAt = millis();
}

bool c5OtaIsC5Image(const uint8_t* h, uint32_t len) {
    return len > 24 && h[0] == 0xE9 && (uint16_t)(h[12] | (h[13] << 8)) == LINK_OTA_ESP32C5;
}

bool c5OtaWouldTake(const uint8_t* buf, uint32_t size, String& err) {
    if (c5OtaBusy()) { err = "a C5 update is already running"; return false; }
    if (!c5OtaIsC5Image(buf, size)) { err = "not an ESP32-C5 image"; return false; }
    if (slotFor(buf, size) == 0xFF) {
        err = "no C5 slot for it: its own kind's slot is the one running, or none is free (c5boot another first)";
        return false;
    }
    return true;
}

bool c5OtaStart(uint8_t* buf, uint32_t size, const uint8_t sha[32], String& err) {
    if (!c5OtaWouldTake(buf, size, err)) { free(buf); return false; }
    target = slotFor(buf, size);
    release();
    slot2At = 0;                   // the update may change what a slot holds: the next answer says
    img = buf;
    imgSize = size;
    memcpy(imgSha, sha, 32);
    acked = 0;
    tries = 0;
    errText[0] = 0;
    ackFresh = false;
    startAt = reportAt = millis();
    st = C5_BEGIN;
    sendBegin();
    if (Serial) Serial.printf("[C5] sending a %u-byte update to the C5\n", size);
    report("erasing");
    return true;
}

bool c5OtaBusy() { return st == C5_BEGIN || st == C5_SEND || st == C5_END; }

uint8_t c5OtaPhase(uint32_t* done, uint32_t* size, const char** err) {
    if (done) *done = st == C5_DONE ? imgSize : acked;
    if (size) *size = imgSize;
    if (err) *err = errText;
    return st;
}

void c5OtaAbort() {
    if (c5OtaBusy()) fail("aborted");
}

static uint32_t manualBootAt;
void c5OtaBoot(uint8_t slot) {
    manualBootAt = ms_stamp(millis());
    bootStart(slot);
}
void c5OtaBootAuto(uint8_t slot) { bootStart(slot); }
uint32_t c5OtaManualBootAge() { return manualBootAt ? millis() - manualBootAt : UINT32_MAX; }
int c5OtaBootPending() { return bootWant; }
void c5OtaBootCancel() {
    if (bootWant >= 0 && !bootHeld) heardAt = 0;
    bootWant = -1;
}
int c5OtaBootDoneSlot() { return bootDoneSlot; }
uint32_t c5OtaBootDoneAge() { return bootDoneAt ? millis() - bootDoneAt : UINT32_MAX; }
const char* c5OtaBootError() { return bootErr; }

bool c5OtaStatus(char* out, size_t n, uint32_t* ageMs) {
    if (!statusAt || !n) return false;
    merged(out, n);
    *ageMs = millis() - statusAt;
    return true;
}

void c5OtaQuery() {
    if (c5OtaBusy()) return;
    shell_link_send(LINK_T_OTA, LINK_OTA_QUERY, 0, nullptr, 0);
}

void c5OtaPrintStatus() {
    if (c5OtaBusy()) { report(C5_STATE[st]); return; }
    printWanted = true;
    shell_link_send(LINK_T_OTA, LINK_OTA_QUERY, 0, nullptr, 0);
    queryAt = millis() + 1500;     // no answer by then: print what we know
}

static void printStatus() {
    printWanted = false;
    if (!Serial) return;
    char txt[C5_STATUS_MAX];
    merged(txt, sizeof(txt));
    size_t n = strlen(txt);
    if (statusAt && n > 1 && txt[0] == '{' && txt[n - 1] == '}')
        Serial.printf("C5 {\"ok\":1,\"age\":%u,\"c5\":%s}\n", (millis() - statusAt) / 1000, txt);
    else
        Serial.println("C5 {\"ok\":0,\"err\":\"no answer from the C5: its firmware predates link updates (flash it once over USB) or the link is down\"}");
}

// The link packet hook (shell.cpp): every LINK_T_OTA_ACK from the C5.
void shell_link_ota_ack(uint8_t a, uint8_t b, const uint8_t* p, int len) {
    if (a == LINK_OTA_QUERY) {
        // the image the C5 is leaving still answers until it restarts: not what it runs next
        if (bootDoneAt && millis() - bootDoneAt < BOOT_DEAF_MS) return;
        if (endDoneAt && millis() - endDoneAt < END_DEAF_MS) return;
        if (len > 6 && !memcmp(p, "{\"s2\":", 6)) {              // a third slot's own packet
            int n = len < (int)sizeof(c5Slot2) - 1 ? len : (int)sizeof(c5Slot2) - 1;
            memcpy(c5Slot2, p, n);
            c5Slot2[n] = 0;
            slot2At = ms_stamp(millis());
            return;
        }
        int n = len < (int)sizeof(c5Status) - 1 ? len : (int)sizeof(c5Status) - 1;
        memcpy(c5Status, p, n);
        c5Status[n] = 0;
        statusAt = millis();
        if (statusAt == 0) statusAt = 1;
        heardAt = statusAt;
        heardPend = (int8_t)c5_status_pend(c5Status);
        if (bootWant >= 0 && bootHeld && heardPend != 1) bootGo = true;   // it answered, confirmed: BOOT next pass
        if (printWanted) queryAt = millis() + 150;                // print once the second packet had its chance
        return;
    }
    if (a == LINK_OTA_BOOT) {
        uint32_t slot = len >= 4 ? link_ota_get32(p) : 0;
        uint32_t now = millis();
        if (b == LINK_OTA_S_OK) {
            // An answer to an earlier BOOT for another slot (a repeat that crossed a new
            // switch) still restarts the C5 there: the switch asked for goes on being asked.
            if (bootWant >= 0 && slot == (uint32_t)bootWant) bootWant = -1;
            bootDoneSlot = (int8_t)slot;
            bootDoneAt = ms_stamp(now);
            statusAt = 0;                       // it ran another image: the new one says what it runs
            heardAt = 0;
            quickUntil = now + QUICK_FOR_MS;
            quickAt = now + 900;                // after its restart (300 ms) and its own start
            shell_link_hold_rate(4000);         // its restart's ROM banner (115200) is no reason to change rate
            if (Serial) Serial.printf("[C5] switching to slot %u, restarting\n", (unsigned)slot);
        } else {
            if (bootWant >= 0 && slot == (uint32_t)bootWant) {
                snprintf(bootErr, sizeof(bootErr), "refused slot %u: %s", (unsigned)slot, link_ota_status_text(b));
                bootWant = -1;
            }
            if (Serial) Serial.printf("ERR c5boot: %s\n", link_ota_status_text(b));
        }
        queryAt = now + 3000;
        return;
    }
    if (len < 4) return;
    ackReq = a;
    ackStatus = b;
    ackNext = link_ota_get32(p);
    ackFresh = true;
}

void c5OtaTick() {
    uint32_t now = millis();
    bool fresh = ackFresh;
    ackFresh = false;
    bootTick(now);

    if (!c5OtaBusy()) {
        // Just switched: what the new image runs, as soon as it can say it.
        if (!statusAt && quickUntil && (int32_t)(now - quickUntil) < 0 && (int32_t)(now - quickAt) >= 0) {
            shell_link_send(LINK_T_OTA, LINK_OTA_QUERY, 0, nullptr, 0);
            quickAt = now + QUICK_MS;
        }
        // Keep asking what the C5 runs: often until it answers (that also
        // confirms a freshly updated C5 image), then twice a minute.
        bool known = statusAt && now - statusAt < 70000;
        if ((int32_t)(now - queryAt) >= 0) {
            if (printWanted) printStatus();
            shell_link_send(LINK_T_OTA, LINK_OTA_QUERY, 0, nullptr, 0);
            queryAt = now + (known ? 30000 : 5000);
        }
        return;
    }
    if (now - reportAt > 1000) { reportAt = now; report(C5_STATE[st]); }

    if (st == C5_BEGIN) {
        if (fresh && ackReq == LINK_OTA_BEGIN) {
            if (ackStatus != LINK_OTA_S_OK) { fail(link_ota_status_text(ackStatus)); return; }
            acked = ackNext < imgSize ? ackNext - ackNext % LINK_OTA_BLOCK : 0;
            st = C5_SEND;
            tries = 0;
            sendBlock();
            return;
        }
        // Erasing 1-3 MB takes the C5 a few seconds; a repeat is answered with where it is.
        if (now - reqAt > 8000) {
            if (++tries > 4) { fail("the C5 does not answer: its firmware predates link updates (flash it once over USB)"); return; }
            sendBegin();
        }
        return;
    }
    if (st == C5_SEND) {
        if (fresh && ackReq == LINK_OTA_DATA_PKT) {
            if (ackStatus == LINK_OTA_S_OK) {
                if (ackNext > acked) { acked = ackNext; tries = 0; }
                if (acked >= imgSize) { st = C5_END; tries = 0; sendEnd(); return; }
            } else if (ackStatus == LINK_OTA_S_RETRY) {
                acked = ackNext;
                if (++tries > 40) { fail("too many link errors"); return; }
            } else {
                fail(link_ota_status_text(ackStatus));
                return;
            }
            sendBlock();
            return;
        }
        // A block takes the C5 ~20 ms to write; no answer by now: it was lost.
        if (now - reqAt > 400) {
            if (++tries > 20) { fail("the C5 stopped answering"); return; }
            sendBlock();
        }
        return;
    }
    if (st == C5_END) {
        if (fresh && ackReq == LINK_OTA_END) {
            if (ackStatus != LINK_OTA_S_OK) { fail(link_ota_status_text(ackStatus)); return; }
            st = C5_DONE;
            release();
            report("done");
            if (Serial) Serial.println("[C5] update installed, the C5 is restarting into it");
            statusAt = 0;
            heardAt = 0;
            endDoneAt = ms_stamp(now);
            slot2At = 0;            // what its slots hold now: the new image's answer says
            queryAt = now + 3000;   // ask the new image soon: that confirms it
            return;
        }
        if (now - reqAt > 5000) {
            if (++tries > 4) { fail("the C5 never confirmed the image"); return; }
            sendEnd();
        }
    }
}
