/* chat.cpp - CHAT: conversations of text and pictures over the mesh (chat.h). */
#include "chat.h"

#include "chat_core.h"
#include "chat_crypto.h"
#include "chat_pq.h"
#include "ms_time.h"

#include <Arduino.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include <esp_heap_caps.h>
#include <esp_spiffs.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <stdarg.h>
#include <string.h>

#include "mesh.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "rb_pace.h"
#include "talk.h"

#include "rb_out_redirect.h"   /* last: the CHAT lines reach the phone over Bluetooth too */

#define CHAT_KEEP 20           /* messages kept for `chat list` (in RAM only: gone at a restart) */
#define CHAT_OUT 8             /* frames still being sent (a text's copies, receipts) */
#define CHAT_ACKS 4            /* who has one of this node's messages, kept for `chat list` */
#define CHAT_GROUPS 16         /* the groups this board is in (NVS "chat", "groups") */
#define CHAT_BODY_MAX (CHAT_HDR_LEN + CHAT_EXT_LEN + 2 + CHAT_SALT_LEN + CHAT_TEXT_MAX + CHAT_TAG_LEN)   /* a sealed group text's: 208 */
#define KEY_ASK_MS 30000UL      /* a node's key asked for this often at most */
#define KEY_ANNOUNCE_MS (15UL * 60 * 1000)   /* this board's key said again this often */
/* A board whose radio a capture shares (a mode's own, or the OUI SPY's own sniffing: rb_mesh.cpp's
 * radio share, radio_share.h) hears the mesh only on its visits to the mesh's channel: RS_VISIT_MS
 * every RS_EVERY_MS, and while it has work of its own. A text's (or an info's) copies go
 * TEXT_GAP_MS apart, closer than a visit is long, for longer than the time between two visits, so
 * one lands in its next visit whenever that comes; they stop as soon as everyone it is for has
 * said they have it (out_done), most often after the first or second (a board that hears all the
 * time says so at once). They went at 0, 0.5 and 1.5 s: on about half the phases of a visit all
 * three missed, and the text waited for the copies again, 4 s on. They go again while nobody has
 * said they have it. Each receipt is said twice; a copy heard again after the receipt asks for it
 * once more. */
#define TEXT_GAP_MS 120
#define TEXT_COPIES 11         /* 1.2 s of copies: a visit's gap (RS_EVERY_MS) and a visit (RS_VISIT_MS) */
#define TEXT_SPAN ((TEXT_COPIES - 1) * TEXT_GAP_MS)
#define TEXT_RETRY_MS 4000     /* no receipt this long after the first copy: the copies again */
#define TEXT_RETRIES 2
#define KEY_WAIT_MS 45000      /* a message, picture or box waits this long at most for its DM's post-quantum key */
#define OLD_NOTE_MS 600000     /* a board from before post-quantum keys: said to the app this often at most */
#define INFO_HOLD_MS 10000     /* a new group's info waits this long at most for its boxes (a member away: the others
                                * keep it unopened PEND_MS, and open it when their box comes) */
#define HOLD_MS 1500           /* the radio kept on the mesh's channel this long, renewed */

/* pictures */
#define PIC_SLOTS 3            /* pictures coming in, or kept whole for `chat picget` */
#define PIC_GAP_MS 40          /* a picture's pieces this far apart at least (the relays get air too) */
#define PIC_WAIT_MS 1800       /* after a round, the reports this long before the next */
#define PIC_ROUNDS 10          /* the first round and nine more at most */
#define PIC_LATE_MS 20000      /* a report this long after the last round still starts one */
#define PIC_QUIET_MS 400       /* a receiver reports this long after the last piece it heard */
#define PIC_AGAIN_MS 2500      /* ... and again this often while pieces are missing */
#define PIC_GIVE_UP_MS 25000   /* no new piece this long: the picture is lost */
#define PIC_TWICE 24           /* a round of this many pieces or fewer sends each twice (a piece
                                * lost once is often lost again: about four in ten went missing
                                * on the bench, a Recon with its phone linked hearing fewer) */
#define PIC_LINE 576           /* a picture's bytes in one CHATPICD line (768 in base64) */

/* A conversation: the whole fleet, one node, or a group. */
enum { CV_ALL, CV_DM, CV_GRP };
struct Conv {
    uint8_t k;
    uint8_t id[3];             /* the node (CV_DM) or the group (CV_GRP) */
};

struct ChatKept {
    uint8_t from[3];
    Conv c;                    /* who it is for */
    uint32_t mid;
    uint8_t kind;              /* CHAT_K_TEXT, CHAT_K_PIECE (a picture) or CHAT_K_INFO */
    uint8_t mine, n, ackN, tries, timer, gone, sealed;
    uint8_t wait;              /* a message of this node's not sent yet: its DM's post-quantum key is being made */
    uint8_t failed;            /* one of this node's that never went (no post-quantum key for it): KEPT_LATE or KEPT_NOANSWER */
    uint32_t sentAt;           /* a message of this node's: its copies' last start (retries) */
    uint32_t at;               /* kept (the disappearing timer runs from it here) */
    int8_t rssi;
    uint16_t len;              /* a text's or an info's bytes; a picture's size */
    uint8_t ack[CHAT_ACKS][3];
    char text[CHAT_TEXT_MAX];  /* a text, or an info's bytes */
};
static ChatKept *s_kept;
static int s_keptN, s_keptNext;
#define KEPT_LATE 1            /* (ChatKept.failed) its key was not made in time */
#define KEPT_NOANSWER 2        /* its board did not answer for one */
static const char *kept_failed_name(uint8_t f) { return f == KEPT_NOANSWER ? "noanswer" : "late"; }
static uint8_t kept_failed_code(const char *why) { return why && strcmp(why, "noanswer") == 0 ? KEPT_NOANSWER : KEPT_LATE; }
static chat_seen_t s_seenOpen, s_seenSealed;   /* (a fleet board cannot push a sealed message's out) */

/* frames being sent: each copy at its own time after the first, or (gap) the first at at[0] and
 * the rest gap apart */
struct ChatOut {
    uint8_t body[CHAT_BODY_MAX];
    uint8_t len, sent, copies;
    uint32_t first;
    uint16_t at[CHAT_COPIES];
    uint16_t gap;
    uint32_t mid;              /* a text's or an info's: its receipts end its copies (out_done); 0 none */
    bool boxWait;              /* a group's info: held while boxG's boxes are queued, INFO_HOLD_MS at most (out_service) */
    uint8_t boxG[3];
};
static ChatOut s_out[CHAT_OUT];

/* the picture this node is sending (one at a time) */
struct PicOut {
    uint8_t *buf;
    int size, expect;
    bool sending, sealed;
    bool waitKey;              /* its DM's post-quantum key being made: the pieces go once it is */
    uint32_t waitAt;
    Conv c;
    uint8_t timer;
    uint8_t key[32];           /* sealed: the conversation's key, and a group's epoch */
    uint16_t epoch;
    uint32_t mid;
    uint8_t n, round, ttl, pass, passes;
    uint8_t want[CHAT_BITS];   /* this round's pieces */
    uint8_t next[CHAT_BITS];   /* the reports' since: the next round's */
    int cursor;
    uint32_t lastSent, waitUntil, endedAt, roundAt;
};
static PicOut s_po;
static uint8_t s_picTtl = 0;   /* bench: `chat picttl N` (0: as meshDirectRange says) */
static uint16_t s_picGap = PIC_GAP_MS;   /* bench: `chat picgap MS` */

/* pictures coming in (and kept whole) */
struct PicIn {
    chat_pic_t r;
    bool used, done, old, sealed;
    int8_t rssi;
    uint32_t lastAt, reportAt, receiptAt, doneAt;
    int outOff;                /* bytes printed as CHATPICD so far; -1 none to print */
    uint32_t stallAt;
};
static PicIn s_pi[PIC_SLOTS];

/* the groups this board is in */
static uint8_t s_grp[CHAT_GROUPS][3];
static int s_grpN = -1;        /* -1: not read from NVS yet */

static void hex_id(const uint8_t id[3], char out[7]) { snprintf(out, 7, "%02X%02X%02X", id[0], id[1], id[2]); }

/* A line for the bench (USB alone: the phone never reads it; never a message's text). */
static void diag(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void diag(const char *fmt, ...)
{
    char b[120];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) rb_out_usb_line("[CHAT] ", b, n < (int)sizeof b ? (size_t)n : sizeof b - 1);
}

static void *big(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

/* ---- conversations ---- */

static Conv conv_of(const chat_msg_t &m)
{
    Conv c = {};
    if (m.flags & CHAT_F_DM) c.k = CV_DM;
    else if (chat_is_grp(&m)) c.k = CV_GRP;
    else c.k = CV_ALL;
    if (c.k != CV_ALL) memcpy(c.id, m.to, 3);
    return c;
}

/* m's header for conversation c. */
static void conv_head(const Conv &c, chat_msg_t &m)
{
    m.flags = c.k == CV_DM ? CHAT_F_DM : 0;
    m.xk = c.k == CV_GRP ? CHAT_X_GRP : 0;
    memcpy(m.to, c.id, 3);
}

/* The line's "to" (a node for a DM, "*" for the fleet and a group: an app from before groups shows
 * a group's message as the fleet's, which in this step every board of the fleet could read) and,
 * for a group, its "g". */
static void conv_fields(const Conv &c, char *out, size_t cap)
{
    char id[7];
    hex_id(c.id, id);
    if (c.k == CV_DM) snprintf(out, cap, "\"to\":\"%s\"", id);
    else if (c.k == CV_GRP) snprintf(out, cap, "\"to\":\"*\",\"g\":\"%s\"", id);
    else snprintf(out, cap, "\"to\":\"*\"");
}

static void groups_load(void)
{
    if (s_grpN >= 0) return;
    s_grpN = 0;
    Preferences p;
    if (!p.begin("chat", true)) return;
    size_t n = p.getBytes("groups", s_grp, sizeof s_grp);
    p.end();
    s_grpN = (int)(n / 3);
}

static void groups_save(void)
{
    Preferences p;
    if (!p.begin("chat", false)) return;
    p.putBytes("groups", s_grp, (size_t)(3 * s_grpN));
    p.end();
}

static bool in_group(const uint8_t id[3])
{
    groups_load();
    for (int i = 0; i < s_grpN; ++i)
        if (memcmp(s_grp[i], id, 3) == 0) return true;
    return false;
}

/* This board in group id: false when it is in CHAT_GROUPS already (none is ever pushed out). */
static bool group_join(const uint8_t id[3])
{
    if (in_group(id)) return true;
    if (s_grpN >= CHAT_GROUPS) {
        diag("groups full: g%02X%02X%02X not joined", id[0], id[1], id[2]);
        return false;
    }
    memcpy(s_grp[s_grpN++], id, 3);
    groups_save();
    return true;
}

static void group_leave(const uint8_t id[3])
{
    groups_load();
    for (int i = 0; i < s_grpN; ++i) {
        if (memcmp(s_grp[i], id, 3) != 0) continue;
        memmove(s_grp[i], s_grp[i + 1], 3 * (s_grpN - i - 1));
        s_grpN--;
        groups_save();
        return;
    }
}

/* ---- kept messages ---- */

static void print_line(const ChatKept &k, bool old)
{
    if (k.gone) return;
    char from[7], to[40], tm[56] = "";
    hex_id(k.from, from);
    conv_fields(k.c, to, sizeof to);
    if (k.timer) snprintf(tm, sizeof tm, ",\"tm\":%u", k.timer);
    if (k.sealed) strncat(tm, ",\"sealed\":1", sizeof tm - strlen(tm) - 1);
    if (k.failed) {   /* (said as it happened too: CHATNOTE; here for an app that was away then) */
        strncat(tm, ",\"failed\":\"", sizeof tm - strlen(tm) - 1);
        strncat(tm, kept_failed_name(k.failed), sizeof tm - strlen(tm) - 1);
        strncat(tm, "\"", sizeof tm - strlen(tm) - 1);
    }
    if (k.kind == CHAT_K_PIECE) {
        Serial.printf("CHATPIC {\"from\":\"%s\",%s,\"mid\":%lu,\"n\":%u,\"size\":%u,\"mine\":%u,\"old\":%u,\"rssi\":%d%s}\n", from,
                      to, (unsigned long)k.mid, k.n, k.len, k.mine, old ? 1 : 0, k.rssi, tm);
        return;
    }
    if (k.kind == CHAT_K_INFO) {
        char b64[CHAT_TEXT_MAX * 4 / 3 + 8];
        size_t w = 0;
        mbedtls_base64_encode((unsigned char *)b64, sizeof b64, &w, (const unsigned char *)k.text, k.len);
        b64[w] = 0;
        Serial.printf("CHATINFO {\"from\":\"%s\",%s,\"mid\":%lu,\"b\":\"%s\",\"mine\":%u,\"old\":%u%s}\n", from, to,
                      (unsigned long)k.mid, b64, k.mine, old ? 1 : 0, k.sealed ? ",\"sealed\":1" : "");
        return;
    }
    static char esc[CHAT_TEXT_MAX * 6 + 1];
    chat_json_escape(k.text, k.len, esc, sizeof esc);
    Serial.printf("CHAT {\"from\":\"%s\",%s,\"mid\":%lu,\"text\":\"%s\",\"mine\":%u,\"old\":%u,\"rssi\":%d%s}\n", from, to,
                  (unsigned long)k.mid, esc, k.mine, old ? 1 : 0, k.rssi, tm);
}

static void print_ack(uint32_t mid, const uint8_t by[3])
{
    char b[7];
    hex_id(by, b);
    Serial.printf("CHATACK {\"mid\":%lu,\"by\":\"%s\"}\n", (unsigned long)mid, b);
}

/* A message into the list, and its line printed unless quiet (a picture's line comes once the
 * app has its bytes). */
static ChatKept *keep(const uint8_t from[3], const Conv &c, uint32_t mid, uint8_t kind, bool mine, int8_t rssi, uint8_t timer,
                      const char *text, int len, uint8_t n, bool quiet, bool sealed = false)
{
    if (!s_kept) s_kept = (ChatKept *)big(CHAT_KEEP * sizeof(ChatKept));
    static ChatKept tmp;
    ChatKept &k = s_kept ? s_kept[s_keptNext] : tmp;
    memset(&k, 0, sizeof k);
    memcpy(k.from, from, 3);
    k.c = c;
    k.mid = mid;
    k.kind = kind;
    k.mine = mine ? 1 : 0;
    k.rssi = rssi;
    k.timer = timer;
    k.n = n;
    k.sealed = sealed ? 1 : 0;
    k.at = millis();
    if (kind == CHAT_K_PIECE) {
        k.len = (uint16_t)len;
    } else {
        k.len = (uint16_t)(len > CHAT_TEXT_MAX ? CHAT_TEXT_MAX : len);
        memcpy(k.text, text, k.len);
    }
    if (s_kept) {
        s_keptNext = (s_keptNext + 1) % CHAT_KEEP;
        if (s_keptN < CHAT_KEEP) s_keptN++;
    }
    if (!quiet) print_line(k, false);
    return &k;
}

static ChatKept *kept_mine(uint32_t mid)
{
    for (int i = 0; s_kept && i < s_keptN; ++i)
        if (s_kept[i].mine && !s_kept[i].gone && s_kept[i].mid == mid) return &s_kept[i];
    return nullptr;
}

static bool receipt_ok(const struct ChatKept &k, const uint8_t by[3]);
static int receipts_wanted(const struct ChatKept &k);
static void out_done(uint32_t mid);

/* Someone has all of one of this node's messages: said once for each. Once everyone it is for has
 * said so, its copies still to go are not sent. */
static void acked(uint32_t mid, const uint8_t by[3])
{
    ChatKept *k = kept_mine(mid);
    if (!k || !receipt_ok(*k, by)) return;
    for (int i = 0; i < k->ackN; ++i)
        if (memcmp(k->ack[i], by, 3) == 0) return;
    if (k->ackN < CHAT_ACKS) memcpy(k->ack[k->ackN++], by, 3);
    print_ack(mid, by);
    if (k->ackN >= receipts_wanted(*k)) out_done(mid);
}

/* receipts said, for a copy heard again (a retry: our receipt was lost) */
struct ChatRcpt {
    uint8_t id[3];
    uint32_t mid, at;
};
static ChatRcpt s_rc[8];
static int s_rcNext;

/* ---- frames out ---- */

static ChatOut *out_slot(const uint8_t *body, int len, int copies)
{
    for (auto &o : s_out) {
        if (o.len && o.sent < o.copies) continue;
        memcpy(o.body, body, (size_t)len);
        o.len = (uint8_t)len;
        o.sent = 0;
        o.copies = (uint8_t)copies;
        o.first = millis();
        o.gap = 0;
        o.mid = 0;
        o.boxWait = false;
        return &o;
    }
    return nullptr;
}

static bool out_add(const uint8_t *body, int len, int copies, uint16_t a0, uint16_t a1, uint16_t a2)
{
    ChatOut *o = out_slot(body, len, copies);
    if (!o) return false;
    o->at[0] = a0;
    o->at[1] = a1;
    o->at[2] = a2;
    return true;
}

/* A text's or an info's copies: the first after delay ms, then TEXT_GAP_MS apart, TEXT_COPIES in
 * all, until the receipts of everyone it is for end them (mid: out_done; 0, all of them go). */
static ChatOut *out_text(const uint8_t *body, int len, uint16_t delay, uint32_t mid)
{
    ChatOut *o = out_slot(body, len, TEXT_COPIES);
    if (!o) return nullptr;
    o->at[0] = delay;
    o->gap = TEXT_GAP_MS;
    o->mid = mid;
    return o;
}

/* Message mid's first copies held back (a group's info, for its boxes). */
static bool out_held(uint32_t mid)
{
    for (auto &o : s_out)
        if (o.len && o.boxWait && o.mid == mid && o.sent < o.copies) return true;
    return false;
}

/* Everyone message mid is for has it: its copies still to go, not sent. */
static void out_done(uint32_t mid)
{
    for (auto &o : s_out)
        if (o.len && o.mid == mid && o.sent < o.copies) o.copies = o.sent;
}

static int boxes_queued(const uint8_t g[3]);

static void out_service(uint32_t now)
{
    for (auto &o : s_out) {
        if (!o.len || o.sent >= o.copies) continue;
        if (o.boxWait) {   /* a group's info: its members' boxes first (one may wait for its DM's post-quantum key) */
            if (boxes_queued(o.boxG) && now - o.first < INFO_HOLD_MS) continue;
            o.boxWait = false;
            o.first = now;
            o.at[0] = 150;
            ChatKept *k = o.mid ? kept_mine(o.mid) : nullptr;
            if (k) k->sentAt = now;   /* (its retry counts from its first copy) */
            meshHoldRadio(150 + TEXT_SPAN + 2500);
        }
        uint32_t at = o.gap ? o.at[0] + (uint32_t)o.sent * o.gap : o.at[o.sent];
        if ((int32_t)(now - (o.first + at)) < 0) continue;
        if (meshSendChat(o.body, o.len)) o.sent++;   /* the queue full: the next pass tries again */
    }
}

/* A report to the sender of message mid: a text's receipt (n 0), else the picture's pieces had. */
static void report(uint32_t mid, const uint8_t sender[3], int n, const uint8_t *have, int copies)
{
    uint8_t b[CHAT_HDR_LEN + 1 + CHAT_BITS];
    int len = chat_build_report(mid, sender, n, have, b, sizeof b);
    uint16_t j = (uint16_t)(esp_random() % 250);   /* several receivers: not all at once */
    if (len) out_add(b, len, copies, j, (uint16_t)(j + 300), (uint16_t)(j + 700));
}

/* ---- keys of a conversation's own: this board's identity, the boards' keys as first heard, the
 * groups' keys (chat_core.h, chat_crypto.h) ----
 *
 * What a board of the fleet that is not in a conversation must not do, and what stops it here:
 *   - have a node's key heard "first" again: the boards' table never pushes a key out (chat_core);
 *   - cut a DM off with a forged key: a change is kept aside and said, the first key still used;
 *     it is trusted only with the fingerprint its safety code showed (`chat trust <id> <fp>`);
 *   - plant a group's key: a box for a group this board is not in is a candidate only, taken when an
 *     info opened with its key lists this board and the box's sender, said by that sender;
 *   - get back in once taken out: an info opened with the key before a change is never applied, a
 *     box comes only from a member as this board knows them, and never for an older key;
 *   - keep a key it was given before it was taken out: the members each key was said to (keyFor) are
 *     kept, and a key one of them is no longer a member of is stale: the next board to seal makes a
 *     new one (also when a member left, or two changes crossed);
 *   - wear the flash out or hold the loop up: keys are saved once, a while after a change, new
 *     nodes and key requests are rationed, and a DM's X25519 is worked out once (two a pass at most
 *     for what comes in).
 */

#define PREV_MS 15000UL        /* a group's key before a change still opens what was on its way this long */
#define PREV_AHEAD_MAX (PREV_MS + 1000UL)   /* prevUntil is never set further ahead (ms_time.h: the window never opens again 24.8 days on) */
#define PEND_N 4               /* sealed messages of this board's conversations kept while their key comes */
#define SIDE_N 2               /* and of others (a group's invitation, a node not known yet) */
#define PEND_MS 20000UL
#define BOXQ_N 24              /* group keys waiting to go to their members: one every BOX_GAP_MS */
#define BOX_GAP_MS 60
#define CAND_N 4               /* group keys given to this board for a group it is not in (yet) */
#define CAND_MS (10UL * 60 * 1000)
#define SAVE_MS 2000           /* the keys saved this long after a change at most */
#define X_PER_PASS 2           /* X25519s a loop pass for what comes in */
#define NEW_PER_MIN 8          /* new boards' keys kept a minute at most */
#define ASK_PER_10S 6          /* keys asked for, every 10 s at most */
#define KEYS_FILE "/chatkeys"
#define KEYS_TMP "/chatkeys.new"
#define PQS_FILE "/chatpqs"      /* this board's ML-KEM identity seed (NVS "chat", "pqs" too, and the keys' trailer) */
#define KEYS_TRAILER (4 + MLKEM768_SEED + 1 + CHAT_PEERS * (4 + 32 + 32))
#define KEYS_MAX (1 + 4 + 32 + 1 + CHAT_PEERS * 68 + 1 + CHAT_GROUPS * (3 + 1 + 2 + 2 + 32 + 1 + 3 * CHAT_MEMBERS_MAX + 1 + 3 * CHAT_MEMBERS_MAX) + KEYS_TRAILER)

static uint8_t s_sk[32], s_pk[32];
static uint8_t s_pqSeed[MLKEM768_SEED];   /* this board's ML-KEM-768 identity, all of it (chat_pq_set_identity) */
static bool s_pqSeedHave;
static bool s_keysUp, s_haveId, s_keysKept, s_keysDirty;
static uint32_t s_keysSeq, s_dirtyAt;
static chat_peers_t *s_peers;
struct GKey {
    uint8_t id[3];
    uint16_t epoch;            /* 0: none */
    uint16_t ver;              /* the version of the info its members came from */
    uint8_t key[32];
    uint8_t prev[32];          /* the key before a change (or the other one made at once), for PREV_MS: RAM only */
    uint16_t prevEpoch;
    uint32_t prevUntil, adoptedAt;   /* adoptedAt: when the current key came in a box (RAM only) */
    uint8_t n;
    uint8_t members[CHAT_MEMBERS_MAX][3];
    uint8_t forN;              /* who the current key was said to (its infos' members): CHAT_MEMBERS_MAX + 1 not known */
    uint8_t keyFor[CHAT_MEMBERS_MAX][3];
    bool used, stale;          /* stale: one it was said to is no longer in it: a new one before this board seals */
    bool pq;                   /* it went only under post-quantum keys (made here, or in a box opened under one); one
                                * from before (boxed under X25519 alone) never seals or opens: a new one first */
    bool prevPq;               /* (prev's, RAM only) */
};
#define FOR_UNKNOWN (CHAT_MEMBERS_MAX + 1)
static GKey *s_gk;             /* [CHAT_GROUPS] */
struct DKey {
    uint8_t id[3], key[32];
    bool used;
};
static DKey *s_dk;             /* [CHAT_PEERS] (PSRAM): DM keys worked out (an X25519 each), while their node's key stands */
static int s_xLeft = X_PER_PASS;
struct Rate {
    uint8_t id[3];
    uint32_t at;
};
static Rate s_asked[16], s_boxed[8];   /* per node: its key asked for; this board's group keys sent it again */
static uint32_t s_askAt, s_newAt;
static int s_askN, s_newN;
static uint32_t s_announceAt;
struct BoxQ {
    uint8_t g[3], to[3];
    bool used;
    uint32_t at;               /* queued (a box waits KEY_WAIT_MS at most for its member's post-quantum key) */
};
static BoxQ s_bq[BOXQ_N];
struct Cand {
    uint8_t g[3], from[3], key[32];
    uint16_t epoch;
    uint32_t at;
    bool used;
};
static Cand s_cand[CAND_N];
struct Pend {
    uint8_t from[3], len;
    uint32_t at;
    uint8_t body[CHAT_BODY_MAX];
};
static Pend *s_pend;           /* [PEND_N + SIDE_N]: this board's conversations, then the others */
static chat_pq_t *s_pq;        /* (PSRAM) DMs' post-quantum keys (chat_pq.h): RAM only, made new after a restart */
static bool s_pendKick;
static uint32_t s_pendAt;      /* a stashed message's own time, while it is tried again */

/* True when id's turn has come (nothing for it within ms), noted now. */
static bool rate_ok(Rate *t, int n, const uint8_t id[3], uint32_t ms)
{
    uint32_t now = millis();
    Rate *pick = nullptr;
    for (int i = 0; i < n; ++i) {
        if (t[i].at && memcmp(t[i].id, id, 3) == 0) {
            if (now - t[i].at < ms) return false;
            t[i].at = ms_stamp(now);
            return true;
        }
        if (!pick) pick = &t[i];
        else if (pick->at && (!t[i].at || (int32_t)(t[i].at - pick->at) < 0)) pick = &t[i];
    }
    memcpy(pick->id, id, 3);
    pick->at = ms_stamp(now);
    return true;
}

/* A budget of n a window: true (and counted) while there is some. */
static bool budget(uint32_t &at, int &used, int n, uint32_t windowMs)
{
    uint32_t now = millis();
    if (!at || now - at >= windowMs) {
        at = ms_stamp(now);
        used = 0;
    }
    if (used >= n) return false;
    used++;
    return true;
}

/* The keys as kept: the identity, the boards' keys (a changed one with the key it changed to), the
 * groups' keys, members and who each key was said to; a sequence number says which copy is the newer. */
static int keys_pack(uint8_t *b, int cap)
{
    int o = 0;
    b[o++] = 2;
    memcpy(b + o, &s_keysSeq, 4);
    o += 4;
    memcpy(b + o, s_sk, 32);
    o += 32;
    int np = o++;
    b[np] = 0;
    for (int i = 0; s_peers && i < CHAT_PEERS; ++i) {
        const chat_peer_t &p = s_peers->p[i];
        if (!p.used || o + 68 > cap) continue;
        memcpy(b + o, p.id, 3);
        b[o + 3] = (uint8_t)((p.changed ? 1 : 0) | (p.pq ? 2 : 0));   /* (2: a board from before ignores it) */
        memcpy(b + o + 4, p.pk, 32);
        o += 36;
        if (p.changed) {
            memcpy(b + o, p.next, 32);
            o += 32;
        }
        b[np]++;
    }
    int ng = o++;
    b[ng] = 0;
    for (int i = 0; s_gk && i < CHAT_GROUPS; ++i) {
        const GKey &k = s_gk[i];
        int forN = k.forN == FOR_UNKNOWN ? 0 : k.forN;
        if (!k.used || o + 42 + 3 * k.n + 3 * forN > cap) continue;
        memcpy(b + o, k.id, 3);
        b[o + 3] = (uint8_t)((k.stale ? 1 : 0) | (k.forN == FOR_UNKNOWN ? 2 : 0) | (k.pq ? 4 : 0));   /* (4: a board from before ignores it) */
        b[o + 4] = (uint8_t)k.epoch;
        b[o + 5] = (uint8_t)(k.epoch >> 8);
        b[o + 6] = (uint8_t)k.ver;
        b[o + 7] = (uint8_t)(k.ver >> 8);
        memcpy(b + o + 8, k.key, 32);
        b[o + 40] = k.n;
        memcpy(b + o + 41, k.members, (size_t)(3 * k.n));
        o += 41 + 3 * k.n;
        b[o++] = (uint8_t)forN;
        memcpy(b + o, k.keyFor, (size_t)(3 * forN));
        o += 3 * forN;
        b[ng]++;
    }
    /* the trailer (a board from before reads up to here, and keeps none of it when it saves): "PQ" 1,
     * this board's ML-KEM identity seed, each board's identity key's hash and its change's */
    if (o + 5 + MLKEM768_SEED > cap) return o;
    b[o++] = 'P';
    b[o++] = 'Q';
    b[o++] = 1;
    b[o++] = s_pqSeedHave ? 1 : 0;
    if (s_pqSeedHave) {
        memcpy(b + o, s_pqSeed, MLKEM768_SEED);
        o += MLKEM768_SEED;
    }
    int nk = o++;
    b[nk] = 0;
    for (int i = 0; s_peers && i < CHAT_PEERS; ++i) {
        const chat_peer_t &p = s_peers->p[i];
        bool nx = p.changed && p.nextHasKh;
        if (!p.used || (!p.hasKh && !nx) || o + 68 > cap) continue;
        memcpy(b + o, p.id, 3);
        b[o + 3] = (uint8_t)((p.hasKh ? 1 : 0) | (nx ? 2 : 0));
        o += 4;
        if (p.hasKh) {
            memcpy(b + o, p.kh, 32);
            o += 32;
        }
        if (nx) {
            memcpy(b + o, p.nextKh, 32);
            o += 32;
        }
        b[nk]++;
    }
    return o;
}

/* b's sequence number, 0 when b is not a copy of the keys (version 1, before keyFor, reads too). */
static uint32_t keys_seq(const uint8_t *b, int n)
{
    if (n < 1 + 4 + 32 + 2 || (b[0] != 1 && b[0] != 2)) return 0;
    uint32_t s;
    memcpy(&s, b + 1, 4);
    return s;
}

/* b into sk, peers and gk (the caller's, zeroed), and the identity seed its trailer has into seed
 * (seedHave): false when it does not read whole. */
static bool keys_unpack(const uint8_t *b, int n, uint8_t sk[32], chat_peers_t *peers, GKey *gk, uint8_t seed[MLKEM768_SEED], bool *seedHave)
{
    *seedHave = false;
    if (!keys_seq(b, n)) return false;
    int v = b[0], o = 5;
    memcpy(sk, b + o, 32);
    o += 32;
    int np = b[o++];
    for (int i = 0; i < np; ++i) {
        if (o + 36 > n) return false;
        bool changed = b[o + 3] & 1;
        if (changed && o + 68 > n) return false;
        if (i < CHAT_PEERS) {
            chat_peer_t &p = peers->p[i];
            memcpy(p.id, b + o, 3);
            memcpy(p.pk, b + o + 4, 32);
            p.changed = changed;
            p.pq = (b[o + 3] & 2) != 0;
            if (changed) memcpy(p.next, b + o + 36, 32);
            p.used = true;
            peers->next = (i + 1) % CHAT_PEERS;
        }
        o += changed ? 68 : 36;
    }
    if (o >= n) return false;
    int ng = b[o++];
    for (int i = 0; i < ng; ++i) {
        int h = v == 1 ? 39 : 41;   /* (version 1: no info version) */
        if (o + h > n) return false;
        int mn = b[o + h - 1];
        if (mn > CHAT_MEMBERS_MAX || o + h + 3 * mn > n) return false;
        GKey k = {};
        memcpy(k.id, b + o, 3);
        k.stale = b[o + 3] & 1;
        k.pq = (b[o + 3] & 4) != 0;   /* (none from before: a new key before this board seals or opens with it) */
        k.epoch = (uint16_t)(b[o + 4] | b[o + 5] << 8);
        if (v == 1) {
            memcpy(k.key, b + o + 6, 32);
        } else {
            k.ver = (uint16_t)(b[o + 6] | b[o + 7] << 8);
            memcpy(k.key, b + o + 8, 32);
        }
        k.n = (uint8_t)mn;
        memcpy(k.members, b + o + h, (size_t)(3 * mn));
        bool forKnown = v == 2 && !(b[o + 3] & 2);
        o += h + 3 * mn;
        k.forN = FOR_UNKNOWN;
        if (v == 2) {
            if (o >= n) return false;
            int fn = b[o++];
            if (fn > CHAT_MEMBERS_MAX || o + 3 * fn > n) return false;
            if (forKnown) {
                k.forN = (uint8_t)fn;
                memcpy(k.keyFor, b + o, (size_t)(3 * fn));
            }
            o += 3 * fn;
        }
        k.used = true;
        if (i < CHAT_GROUPS) gk[i] = k;
    }
    /* the trailer: none (firmware from before saved these), or one this firmware wrote, whole */
    if (o + 4 > n || b[o] != 'P' || b[o + 1] != 'Q' || b[o + 2] != 1) return true;
    bool hasSeed = b[o + 3] & 1;
    o += 4;
    if (hasSeed) {
        if (o + MLKEM768_SEED > n) return false;
        memcpy(seed, b + o, MLKEM768_SEED);
        o += MLKEM768_SEED;
    }
    if (o >= n) return false;
    int nk = b[o++];
    for (int i = 0; i < nk; ++i) {
        if (o + 4 > n) return false;
        uint8_t f = b[o + 3];
        int len = 4 + (f & 1 ? 32 : 0) + (f & 2 ? 32 : 0);
        if (o + len > n) return false;
        chat_peer_t *p = chat_peer_find(peers, b + o);
        int q = o + 4;
        if (p && (f & 1)) {
            memcpy(p->kh, b + q, 32);
            p->hasKh = true;
        }
        if (f & 1) q += 32;
        if (p && (f & 2) && p->changed) {
            memcpy(p->nextKh, b + q, 32);
            p->nextHasKh = true;
        }
        o += len;
    }
    *seedHave = hasSeed;
    return true;
}

/* SPIFFS as the mesh's counter uses it: mounted, never formatted here (the modes format it). */
static bool keys_fs(void) { return esp_spiffs_mounted(NULL) || SPIFFS.begin(false); }

/* The keys to NVS and SPIFFS (a new file, then put in the old one's place: a write cut short leaves
 * the old one), now. */
static void keys_save_now(void)
{
    s_keysDirty = false;
    if (!s_peers || !s_gk || !s_haveId) return;
    uint8_t *b = (uint8_t *)big(KEYS_MAX);
    if (!b) return;
    s_keysSeq++;
    int n = keys_pack(b, KEYS_MAX);
    Preferences p;
    bool nvs = p.begin("chat", false) && p.putBytes("keys", b, (size_t)n) == (size_t)n;
    if (nvs) p.end();
    bool fs = false;
    const char *why = "not mounted";   /* (SPIFFS that no mode has formatted yet) */
    if (keys_fs()) {
        File f = SPIFFS.open(KEYS_TMP, "w");
        why = "not opened";
        if (f) {
            fs = f.write(b, (size_t)n) == (size_t)n;
            f.close();
            why = fs ? "" : "short write (full?)";
            if (fs) {
                SPIFFS.remove(KEYS_FILE);
                fs = SPIFFS.rename(KEYS_TMP, KEYS_FILE);
                if (!fs) why = "not renamed";
            }
        }
    }
    memset(b, 0, (size_t)n);
    free(b);
    s_keysKept = nvs || fs;
    if (!nvs || !fs)
        diag("keys kept in %s%s%s%s", nvs ? "NVS" : fs ? "SPIFFS" : "NEITHER (NVS full)", nvs && !fs ? " only: SPIFFS " : "", nvs && !fs ? why : "",
             !nvs && !fs ? why : "");
}

/* A change to keep: saved a while later (keys_service), once for many. */
static void keys_dirty(void)
{
    if (!s_keysDirty) s_dirtyAt = millis();
    s_keysDirty = true;
}

static bool x_take(void);
static void pq_init(void);
static void pq_identity(const uint8_t *fromKeys);

/* The keys read back: the newest copy that reads whole (NVS, SPIFFS, and SPIFFS's new file when
 * a save was cut between its write and its rename), else the next; with none whole, the identity
 * from the newest that has one; made new only with no copy at all, and only once the radio is up
 * (its random numbers are the hardware's then). */
static void keys_load(void)
{
    if (s_keysUp) return;
    if (!s_peers) s_peers = (chat_peers_t *)big(sizeof(chat_peers_t));
    if (!s_gk) s_gk = (GKey *)big(CHAT_GROUPS * sizeof(GKey));
    if (!s_dk) s_dk = (DKey *)big(CHAT_PEERS * sizeof(DKey));
    if (!s_pq && (s_pq = (chat_pq_t *)big(sizeof(chat_pq_t))) != nullptr) pq_init();   /* (none: no DM goes, nothing to seal it under) */
    if (!s_peers || !s_gk || !s_dk) return;
    uint8_t *c[3] = { (uint8_t *)big(KEYS_MAX), (uint8_t *)big(KEYS_MAX), (uint8_t *)big(KEYS_MAX) };
    int len[3] = { 0, 0, 0 };
    Preferences p;
    if (c[0] && p.begin("chat", true)) {
        len[0] = (int)p.getBytes("keys", c[0], KEYS_MAX);
        p.end();
    }
    if (keys_fs()) {
        const char *names[2] = { KEYS_FILE, KEYS_TMP };
        for (int i = 0; i < 2; ++i) {
            if (!c[1 + i]) continue;
            File h = SPIFFS.open(names[i], "r");
            if (h) {
                len[1 + i] = (int)h.read(c[1 + i], KEYS_MAX);
                h.close();
            }
        }
    }
    uint32_t seq[3];
    int order[3] = { 0, 1, 2 };
    for (int i = 0; i < 3; ++i) seq[i] = c[i] ? keys_seq(c[i], len[i]) : 0;
    for (int i = 0; i < 3; ++i)   /* newest first (sequence numbers compared as a counter that may wrap) */
        for (int j = i + 1; j < 3; ++j)
            if (seq[order[j]] && (!seq[order[i]] || (int32_t)(seq[order[j]] - seq[order[i]]) > 0)) {
                int t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
    bool ok = false, seedHave = false;
    uint8_t seed[MLKEM768_SEED];
    for (int i = 0; i < 3 && !ok; ++i) {
        int k = order[i];
        if (!seq[k]) continue;
        memset(s_peers, 0, sizeof(chat_peers_t));
        memset(s_gk, 0, CHAT_GROUPS * sizeof(GKey));
        ok = keys_unpack(c[k], len[k], s_sk, s_peers, s_gk, seed, &seedHave) && chat_x25519_pub(s_pk, s_sk);
        if (ok) {
            s_keysSeq = seq[order[0]];
            if (i) {
                diag("keys: the newest copy did not read whole, an older one taken");
                keys_dirty();
            }
        }
    }
    if (!ok) {
        memset(s_peers, 0, sizeof(chat_peers_t));
        memset(s_gk, 0, CHAT_GROUPS * sizeof(GKey));
        for (int i = 0; i < 3 && !ok; ++i) {   /* (copies cut short: the identity at least) */
            int k = order[i];
            if (!seq[k]) continue;
            memcpy(s_sk, c[k] + 5, 32);
            ok = chat_x25519_pub(s_pk, s_sk);
            if (ok) {
                s_keysSeq = seq[order[0]];
                keys_dirty();
                diag("keys: no copy read whole: the identity kept, the rest gone");
            }
        }
    }
    for (int i = 0; i < 3; ++i)
        if (c[i]) {
            memset(c[i], 0, KEYS_MAX);
            free(c[i]);
        }
    if (ok) {
        s_keysUp = s_haveId = s_keysKept = true;
        pq_identity(ok && seedHave ? seed : nullptr);
        memset(seed, 0, sizeof seed);
        return;
    }
    memset(seed, 0, sizeof seed);
    if (!talk_mesh_up()) return;   /* the first start: made once the radio is up (tried again then) */
    bool made = false;
    for (int i = 0; i < 3 && !made; ++i) made = chat_x25519_keygen(s_sk, s_pk);
    if (!made) return;
    s_keysUp = s_haveId = true;
    pq_identity(nullptr);
    keys_save_now();
    diag("identity made%s", s_keysKept ? "" : ": NOT kept");
}

/* This board's ML-KEM-768 identity (chat_pq.h): its seed from NVS, else SPIFFS, else the keys'
 * trailer (fromKeys); made once with none at all, once the radio is up (tried again then), and kept
 * in all three (a copy missing or not the same: put back). Each board's KEY says its hash: until it is
 * here, no KEY goes (boards would take this one for one from before). */
static void pq_identity(const uint8_t *fromKeys)
{
    if (s_pqSeedHave) return;
    uint8_t a[MLKEM768_SEED], b[MLKEM768_SEED];
    bool nvs = false, fs = false, mounted = keys_fs(), made = false;
    Preferences p;
    if (p.begin("chat", true)) {
        nvs = p.getBytes("pqs", a, MLKEM768_SEED) == MLKEM768_SEED;
        p.end();
    }
    if (mounted) {
        File h = SPIFFS.open(PQS_FILE, "r");
        if (h) {
            fs = h.read(b, MLKEM768_SEED) == MLKEM768_SEED;
            h.close();
        }
    }
    if (nvs) {
        memcpy(s_pqSeed, a, MLKEM768_SEED);
    } else if (fs) {
        memcpy(s_pqSeed, b, MLKEM768_SEED);
    } else if (fromKeys) {
        memcpy(s_pqSeed, fromKeys, MLKEM768_SEED);
    } else {
        if (!talk_mesh_up()) return;   /* (the hardware's random numbers once the radio is up) */
        chat_random(s_pqSeed, MLKEM768_SEED);
        made = true;
    }
    bool fsSame = fs && memcmp(b, s_pqSeed, MLKEM768_SEED) == 0, keptN = nvs, keptF = fsSame;
    memset(a, 0, sizeof a);
    memset(b, 0, sizeof b);
    s_pqSeedHave = true;
    if (!nvs) {
        Preferences w;
        keptN = w.begin("chat", false) && w.putBytes("pqs", s_pqSeed, MLKEM768_SEED) == MLKEM768_SEED;
        w.end();
    }
    if (!fsSame && mounted) {
        File f = SPIFFS.open(PQS_FILE, "w");
        if (f) {
            keptF = f.write(s_pqSeed, MLKEM768_SEED) == MLKEM768_SEED;
            f.close();
        }
    }
    if (made || !keptN || !keptF)
        diag("post-quantum identity %s, kept in %s", made ? "made" : "read back", keptN && keptF ? "NVS and SPIFFS" : keptN ? "NVS only" : keptF ? "SPIFFS only" : "NEITHER (NVS full?)");
    if (!fromKeys || memcmp(fromKeys, s_pqSeed, MLKEM768_SEED) != 0) keys_dirty();   /* (the trailer's copy) */
    if (s_pq) chat_pq_set_identity(s_pq, s_pqSeed);
}

/* A board's key (state: me, me-unsaved, new, ok, changed), and for another board where its DMs are:
 * "pq" up (a key of their own, ML-KEM-768 with X25519), making (one on its way), silent (it did not
 * answer the last exchange: away, or firmware from before ML-KEM, which nothing ever goes to) or none
 * (no key of their own yet), "mlkem" 1 once it has answered one. */
static void print_key(const uint8_t id[3], const uint8_t *pk, const uint8_t *kh, const uint8_t *next, const uint8_t *nextKh, const char *state)
{
    uint8_t fp[8], nf[8], self[3];
    chat_key_fp(fp, pk, kh);   /* (the safety code covers both keys: X25519 and the ML-KEM identity's hash) */
    char ids[7], nx[32] = "", pq[40] = "";
    hex_id(id, ids);
    if (next) {
        chat_key_fp(nf, next, nextKh);
        snprintf(nx, sizeof nx, ",\"next\":\"%02x%02x%02x%02x%02x%02x%02x%02x\"", nf[0], nf[1], nf[2], nf[3], nf[4], nf[5], nf[6], nf[7]);
    }
    meshSelfId(self);
    if (s_pq && memcmp(id, self, 3) != 0) {
        chat_peer_t *p = s_peers ? chat_peer_find(s_peers, id) : nullptr;
        snprintf(pq, sizeof pq, ",\"pq\":\"%s\"%s", chat_pq_state_name(chat_pq_state(s_pq, id, millis())), p && p->pq ? ",\"mlkem\":1" : "");
    }
    Serial.printf("CHATKEY {\"id\":\"%s\",\"fp\":\"%02x%02x%02x%02x%02x%02x%02x%02x\"%s,\"state\":\"%s\"%s}\n", ids, fp[0], fp[1], fp[2],
                  fp[3], fp[4], fp[5], fp[6], fp[7], nx, state, pq);
}

static void print_peer(const uint8_t id[3], const char *state)
{
    chat_peer_t *p = s_peers ? chat_peer_find(s_peers, id) : nullptr;
    if (p)
        print_key(id, p->pk, p->hasKh ? p->kh : nullptr, p->changed ? p->next : nullptr, p->changed && p->nextHasKh ? p->nextKh : nullptr,
                  p->changed ? "changed" : state);
}

static void print_gkey(const GKey &k, const uint8_t *from)
{
    char gs[7], fs[24] = "";
    hex_id(k.id, gs);
    if (from) {
        char f[7];
        hex_id(from, f);
        snprintf(fs, sizeof fs, ",\"from\":\"%s\"", f);
    }
    /* "pq" 1: a key handed out only under post-quantum keys (one from before is made new before
     * anything goes under it) */
    Serial.printf("CHATGKEY {\"g\":\"%s\",\"epoch\":%u%s%s}\n", gs, k.used ? k.epoch : 0, fs, k.used && k.epoch && k.pq ? ",\"pq\":1" : "");
}

/* This board's key to every node, or (request) a request for node to's key (to null: every node's). */
static void key_frame(const uint8_t *to, bool request)
{
    keys_load();
    if (!s_haveId) return;
    const uint8_t *kh = s_pq ? chat_pq_identity_hash(s_pq) : nullptr;
    if (!request && s_pq && !kh) return;   /* (its ML-KEM identity not made yet: the KEY waits for it) */
    uint8_t b[CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_KEY_LEN];
    int n = chat_build_key(esp_random(), to, request ? nullptr : s_pk, request ? nullptr : kh, b, sizeof b);
    if (n) out_text(b, n, 0, 0);   /* (its copies as a text's: a board that scans hears one) */
}

static int out_free_n(void);

/* Node id's key asked for (KEY_ASK_MS apart for a node, ASK_PER_10S in all, never into the frames
 * this board's own messages need). Asked by name, a node also sends again the keys of its groups
 * that id is in (key_in). */
static void key_need(const uint8_t id[3])
{
    if (out_free_n() < 3 || !rate_ok(s_asked, 16, id, KEY_ASK_MS)) return;
    if (budget(s_askAt, s_askN, ASK_PER_10S, 10000)) key_frame(id, true);
}

static void dk_forget(const uint8_t id[3])
{
    for (int i = 0; s_dk && i < CHAT_PEERS; ++i)
        if (s_dk[i].used && memcmp(s_dk[i].id, id, 3) == 0) memset(&s_dk[i], 0, sizeof s_dk[i]);
}

/* An X25519 for what came in: X_PER_PASS a loop pass (the rest waits for the next pass). */
static bool x_take(void)
{
    if (s_xLeft <= 0) {
        s_pendKick = true;
        return false;
    }
    s_xLeft--;
    return true;
}

/* The key of the direct messages with peer: 1 here (into key), 0 its node's key not here, -1 not
 * now (paced: what came in waits a pass). paced: for what comes in. */
static int dm_key(const uint8_t peer[3], uint8_t key[32], bool paced)
{
    keys_load();
    if (!s_haveId || !s_dk) return 0;
    for (int i = 0; i < CHAT_PEERS; ++i)
        if (s_dk[i].used && memcmp(s_dk[i].id, peer, 3) == 0) {
            memcpy(key, s_dk[i].key, 32);
            return 1;
        }
    const uint8_t *pk = s_peers ? chat_peer_key(s_peers, peer) : nullptr;
    if (!pk) return 0;
    if (paced && !x_take()) return -1;
    uint8_t shared[32], self[3];
    meshSelfId(self);
    bool ok = chat_x25519(shared, s_sk, pk);
    if (ok) {
        chat_dm_key(key, shared, self, peer);
        DKey *d = nullptr;
        for (int i = 0; i < CHAT_PEERS && !d; ++i)
            if (!s_dk[i].used) d = &s_dk[i];
        if (!d) d = &s_dk[esp_random() % CHAT_PEERS];   /* (as many as the boards' keys: not reached) */
        memcpy(d->id, peer, 3);
        memcpy(d->key, key, 32);
        d->used = true;
    }
    memset(shared, 0, sizeof shared);
    return ok ? 1 : 0;
}

/* ---- a DM's post-quantum key (chat_pq.h): ML-KEM-768 over K0, made by the two boards over the mesh ---- */

static int pq_k0(void *, const uint8_t peer[3], uint8_t key[32], bool paced)
{
    int d = dm_key(peer, key, paced);
    if (d == 0) key_need(peer);
    return d;
}

/* An exchange's frame straight to the mesh (its pieces spaced by chat_pq): to a board in direct
 * range alone, else carried on; never over a voice on the air. */
static bool pq_send(void *, const uint8_t peer[3], const uint8_t *f, int len)
{
    if (talk_voice_air()) return false;
    if (!meshSendChat(f, (uint8_t)len, meshDirectRange(peer, 60000) ? 1 : 4)) return false;
    meshHoldRadio(HOLD_MS);
    return true;
}

static void pq_changed(void *, const uint8_t peer[3], int, bool capable)
{
    chat_peer_t *p = s_peers ? chat_peer_find(s_peers, peer) : nullptr;
    if (p && capable && !p->pq) {   /* kept with its key: its keys made ahead of time after a restart */
        p->pq = true;
        keys_dirty();
    }
    if (p) print_peer(peer, "ok");   /* (the app shows what the DMs stand on) */
    s_pendKick = true;               /* what waited for the key: tried again */
}

/* The hash of peer's ML-KEM identity key, as its KEY said it: 1, 0 not heard yet (asked for), -1
 * its KEY came without one (firmware from before: nothing goes to it). */
static int pq_kh(void *, const uint8_t peer[3], uint8_t kh[32])
{
    chat_peer_t *p = s_peers ? chat_peer_find(s_peers, peer) : nullptr;
    if (p && p->hasKh) {
        memcpy(kh, p->kh, 32);
        return 1;
    }
    if (p && p->saidOld) return -1;
    key_need(peer);
    return 0;
}

static bool pq_known(void *, const uint8_t peer[3])
{
    chat_peer_t *p = s_peers ? chat_peer_find(s_peers, peer) : nullptr;
    return p && p->pq;
}

static void pq_say(void *, const char *line) { diag("%s", line); }

static void pq_init(void)
{
    uint8_t self[3];
    meshSelfId(self);
    chat_pq_io_t io = { nullptr, pq_k0, pq_kh, pq_send, pq_changed, pq_known, pq_say };
    chat_pq_init(s_pq, &io, self);
    if (s_pqSeedHave) chat_pq_set_identity(s_pq, s_pqSeed);
}

/* A line for the app about something that happened on its own, never an answer to a command (an ERR
 * would end the app's wait for one): CHATNOTE {"id":"AD5484","why":"late"|"noanswer"|"old"[,"mid"|"pic":n]}. */
static void note(const uint8_t id[3], const char *why, const char *what = nullptr, uint32_t n = 0)
{
    char x[32] = "";
    if (what) snprintf(x, sizeof x, ",\"%s\":%lu", what, (unsigned long)n);
    Serial.printf("CHATNOTE {\"id\":\"%02X%02X%02X\",\"why\":\"%s\"%s}\n", id[0], id[1], id[2], why, x);
}

/* Something a board sealed under X25519 alone, or under a group's key from before (firmware from
 * before post-quantum keys): not taken, and said (once in a while a board). */
static void old_board(const uint8_t from[3])
{
    static Rate said[8];
    diag("from %02X%02X%02X: not under a post-quantum key (firmware from before): not taken", from[0], from[1], from[2]);
    if (rate_ok(said, 8, from, OLD_NOTE_MS)) note(from, "old");
}

/* The key to seal something for peer with: 1 (key: the DM's own, post-quantum), 0 none yet: *waiting
 * when an exchange for it is on its way or to be begun (it can wait for it), else its board's key is
 * not here (asked for). Never K0 alone: nothing goes to a board that has no ML-KEM. */
static int dm_send_key(const uint8_t peer[3], uint8_t key[32], bool *waiting = nullptr)
{
    if (waiting) *waiting = false;
    keys_load();
    if (!s_pq) return 0;   /* (no memory for its keys: nothing goes) */
    if (chat_pq_send_key(s_pq, peer, millis(), key)) return 1;
    if (waiting) *waiting = s_peers && chat_peer_key(s_peers, peer) != nullptr;
    return 0;
}

/* What waits for peer's post-quantum key (since at) waits no more: "late" after KEY_WAIT_MS, and at once
 * "noanswer" when its board is not known to have ML-KEM and did not answer the exchange begun for it
 * (away, or a board from before); null while it waits. */
static const char *key_given_up(const uint8_t peer[3], uint32_t at, uint32_t now)
{
    if (now - at > KEY_WAIT_MS) return "late";
    if (s_pq && !pq_known(nullptr, peer) && chat_pq_state(s_pq, peer, now) == CHAT_PQ_SILENT) return "noanswer";
    return nullptr;
}

/* A frame from peer under its DM's key: open() tried with each it may be under (the DM's own, the
 * one being confirmed, the one before), then K0 alone, only to tell a board from before ML-KEM: 1
 * opened, 0 its board's key not here (asked for) or not now (paced), -1 none opened it, -2 it was
 * under K0 alone (not taken: old_board). */
template <typename F> static int dm_open(const uint8_t peer[3], bool paced, F open)
{
    keys_load();
    if (!s_pq) return -1;
    uint8_t keys[4][32], kinds[4] = { 0, 0, 0, 0 };
    uint32_t now = millis();
    int n = chat_pq_open_keys(s_pq, peer, now, paced, keys, kinds);
    if (n == 0) key_need(peer);
    int r = n > 0 ? -1 : 0;
    for (int i = 0; i < n && r == -1; ++i)
        if (open(keys[i])) {
            r = kinds[i] == CHAT_PQ_K_ZERO ? -2 : 1;
            chat_pq_opened(s_pq, peer, kinds[i], now);
        }
    if (r == -1) chat_pq_unopened(s_pq, peer, now);
    if (r == -2) old_board(peer);
    memset(keys, 0, sizeof keys);
    return r;
}

static GKey *gk_find(const uint8_t g[3])
{
    keys_load();
    for (int i = 0; s_gk && i < CHAT_GROUPS; ++i)
        if (s_gk[i].used && memcmp(s_gk[i].id, g, 3) == 0) return &s_gk[i];
    return nullptr;
}

/* A new group's key, in a free place: none when full (a group's key is never pushed out). */
static GKey *gk_new(const uint8_t g[3])
{
    keys_load();
    if (!s_gk) return nullptr;
    for (int i = 0; i < CHAT_GROUPS; ++i) {
        if (s_gk[i].used) continue;
        GKey *k = &s_gk[i];
        memset(k, 0, sizeof *k);
        memcpy(k->id, g, 3);
        k->forN = FOR_UNKNOWN;
        k->used = true;
        return k;
    }
    diag("group keys full: g%02X%02X%02X not kept", g[0], g[1], g[2]);
    return nullptr;
}

static void gk_forget(const uint8_t g[3])
{
    GKey *k = gk_find(g);
    if (!k) return;
    memset(k, 0, sizeof *k);
    memcpy(k->id, g, 3);
    print_gkey(*k, nullptr);   /* epoch 0: none */
    k->id[0] = k->id[1] = k->id[2] = 0;
    for (auto &q : s_bq)
        if (q.used && memcmp(q.g, g, 3) == 0) q.used = false;
    keys_dirty();
}

static bool ids_has(const uint8_t (*ids)[3], int n, const uint8_t id[3])
{
    for (int i = 0; i < n; ++i)
        if (memcmp(ids[i], id, 3) == 0) return true;
    return false;
}

static bool gk_has(const GKey &k, const uint8_t id[3]) { return ids_has(k.members, k.n, id); }

/* Whether k's current key went (as far as this board knows) to one no longer a member: then stale. */
static void gk_check_taint(GKey &k)
{
    if (k.forN == FOR_UNKNOWN) return;
    for (int i = 0; i < k.forN; ++i)
        if (!gk_has(k, k.keyFor[i])) {
            if (!k.stale) diag("g%02X%02X%02X: its key went to one not in it now: a new one before sealing", k.id[0], k.id[1], k.id[2]);
            k.stale = true;
            return;
        }
}

/* The ones k's current key was said to gain these (an info under it). */
static void gk_said_to(GKey &k, const uint8_t (*ids)[3], int n)
{
    if (k.forN == FOR_UNKNOWN) k.forN = 0;
    for (int i = 0; i < n; ++i)
        if (!ids_has(k.keyFor, k.forN, ids[i]) && k.forN < CHAT_MEMBERS_MAX) memcpy(k.keyFor[k.forN++], ids[i], 3);
}

/* Group k's key to member to, in a box sealed under their DM key: queued, one every BOX_GAP_MS
 * (box_service), so a big group's boxes never hold the loop up. */
static void box_to(const GKey &k, const uint8_t to[3])
{
    uint8_t self[3];
    meshSelfId(self);
    if (memcmp(to, self, 3) == 0) return;
    BoxQ *free_ = nullptr;
    for (auto &q : s_bq) {
        if (q.used && memcmp(q.g, k.id, 3) == 0 && memcmp(q.to, to, 3) == 0) return;   /* queued already */
        if (!q.used && !free_) free_ = &q;
    }
    if (!free_) {
        diag("box queue full");
        return;
    }
    memcpy(free_->g, k.id, 3);
    memcpy(free_->to, to, 3);
    free_->used = true;
    free_->at = millis();
}

/* Boxes queued for group g (an info that waits for them goes after: send_msg). */
static int boxes_queued(const uint8_t g[3])
{
    int n = 0;
    for (auto &q : s_bq)
        if (q.used && memcmp(q.g, g, 3) == 0) n++;
    return n;
}

/* This board's keys of the groups node id is in, to it again (asked by name, its key first heard,
 * trusted). */
static void boxes_for(const uint8_t id[3], bool force)
{
    if (!force && !rate_ok(s_boxed, 8, id, 10000)) return;
    for (int i = 0; s_gk && i < CHAT_GROUPS; ++i)   /* (a key from before never goes in a box: a new one first) */
        if (s_gk[i].used && s_gk[i].epoch && s_gk[i].pq && s_gk[i].n && gk_has(s_gk[i], id)) box_to(s_gk[i], id);
}

static int out_free_n(void)
{
    int n = 0;
    for (auto &o : s_out)
        if (!o.len || o.sent >= o.copies) n++;
    return n;
}

static bool out_free(void) { return out_free_n() > 0; }

static void box_service(uint32_t now)
{
    static uint32_t at;
    if (now - at < BOX_GAP_MS || out_free_n() < 2) return;   /* (a frame left for this board's own message) */
    for (auto &q : s_bq) {
        if (!q.used) continue;
        GKey *k = gk_find(q.g);
        if (!k || !k->epoch || !k->pq || !gk_has(*k, q.to)) {   /* gone, from before, or no longer in it */
            q.used = false;
            continue;
        }
        uint8_t dk[32], self[3];
        meshSelfId(self);
        bool waiting = false;
        if (!dm_send_key(q.to, dk, &waiting)) {
            const char *why = waiting ? key_given_up(q.to, q.at, now) : "nokey";
            if (!why) continue;   /* its post-quantum key on its way: the others meanwhile */
            diag("box for %02X%02X%02X: not sent (%s)", q.to[0], q.to[1], q.to[2], why);
            q.used = false;   /* (asked by name later, or its key first heard: boxes_for) */
            continue;
        }
        q.used = false;
        at = now;
        uint8_t b[CHAT_BODY_MAX];
        int n = chat_build_box(esp_random(), q.to, dk, self, k->id, k->epoch, k->key, b, sizeof b);
        memset(dk, 0, sizeof dk);
        if (n) out_text(b, n, 0, 0);   /* (as a text's: a member whose board scans hears one) */
        meshHoldRadio(TEXT_SPAN + 1000);
        return;   /* one a pass */
    }
}

/* Group k gets a new key (the one before kept a while for what is on its way), to every member. */
static void gk_rekey(GKey &k)
{
    if (k.epoch && k.pq) {
        memcpy(k.prev, k.key, 32);
        k.prevEpoch = k.epoch;
        k.prevUntil = millis() + PREV_MS;
        k.prevPq = true;
    } else {   /* (one from before is not kept for what is on its way: nothing opens under it) */
        memset(k.prev, 0, 32);
        k.prevEpoch = 0;
        k.prevPq = false;
    }
    chat_random(k.key, 32);
    k.epoch = (uint16_t)(k.epoch + 1);
    if (!k.epoch) k.epoch = 1;
    k.stale = false;
    k.pq = true;   /* (its boxes go under post-quantum keys alone) */
    k.forN = 0;
    gk_said_to(k, k.members, k.n);   /* said to the members as they are now, and no one else */
    keys_dirty();
    for (int j = 0; j < k.n; ++j) box_to(k, k.members[j]);
    uint8_t self[3];
    meshSelfId(self);
    print_gkey(k, self);
}

/* A group's info this board sends (the app's): a new key whenever its members change (one taken
 * out cannot read what follows; one put in cannot read what came before), when it has none, or when
 * the one it has is stale. old: the key before, when someone was taken out (the info goes under it
 * too, so they read that they were). Leaving, this board makes none (send_msg). */
static GKey *members_update(const uint8_t g[3], const chat_info_t &i, uint8_t old[32], uint16_t *oldEpoch)
{
    *oldEpoch = 0;
    GKey *k = gk_find(g);
    bool fresh = !k;
    if (!k) k = gk_new(g);
    if (!k) return nullptr;
    bool out = false, changed = fresh || !k->epoch || k->stale || !k->pq || k->n != i.n;
    for (int j = 0; j < k->n; ++j)
        if (!chat_info_has(&i, k->members[j])) out = changed = true;
    if (out && k->epoch && k->pq) {   /* (one from before: nothing more under it) */
        memcpy(old, k->key, 32);
        *oldEpoch = k->epoch;
    }
    k->n = i.n;
    memcpy(k->members, i.members, (size_t)(3 * i.n));
    k->ver = i.ver;
    if (changed) gk_rekey(*k);   /* (keeps them, and sends the boxes) */
    else keys_dirty();
    for (auto &c : s_cand)
        if (c.used && memcmp(c.g, g, 3) == 0) c.used = false;
    return k;
}

/* A KEY frame heard: a board's key (kept as first heard; this board's group keys to it when it is
 * in one), or a request for this board's. */
static void key_in(const uint8_t from[3], const chat_msg_t &m)
{
    keys_load();
    if (!s_haveId) return;
    if (m.textLen == 0) {
        static uint32_t lastAt;
        uint32_t now = millis();
        if (!lastAt || now - lastAt > 5000) {
            lastAt = ms_stamp(now);
            key_frame(nullptr, false);
        }
        /* asked by name: a member that could not open a group's message, or missed a box */
        if (m.flags & CHAT_F_DM) boxes_for(from, false);
        return;
    }
    if (!s_peers) return;
    bool known = chat_peer_find(s_peers, from) != nullptr;
    if (!known && !budget(s_newAt, s_newN, NEW_PER_MIN, 60000)) return;   /* (many new ids at once: a flood) */
    const uint8_t *pk = (const uint8_t *)m.text, *kh = m.textLen == CHAT_KEY_LEN ? pk + 32 : nullptr;
    int r = chat_peer_heard(s_peers, from, pk, kh);
    if (r == 0) return;
    if (r == -2) {
        diag("boards' keys full: %02X%02X%02X's not kept", from[0], from[1], from[2]);
        return;
    }
    keys_dirty();
    print_peer(from, r == 2 ? "ok" : "new");
    if (r < 0) return;   /* a change: said, kept aside; the keys kept still used */
    if (r == 2 && s_pq) chat_pq_identity_heard(s_pq, from, millis());   /* (a board updated: asked at once) */
    boxes_for(from, true);
    s_pendKick = true;
}

/* A candidate for group g's key (a box from a node, for a group this board has no members for):
 * kept, one a sender, until an info opened with it takes it (cand_take) or it is old. */
static void cand_keep(const uint8_t g[3], const uint8_t from[3], uint16_t epoch, const uint8_t key[32])
{
    uint32_t now = millis();
    Cand *pick = nullptr;
    for (auto &c : s_cand) {
        if (c.used && now - c.at > CAND_MS) c.used = false;
        if (c.used && memcmp(c.g, g, 3) == 0 && memcmp(c.from, from, 3) == 0) {
            pick = &c;
            break;
        }
    }
    if (!pick)
        for (auto &c : s_cand)
            if (!c.used) {
                pick = &c;
                break;
            }
    if (!pick)
        for (auto &c : s_cand)
            if (!pick || (int32_t)(c.at - pick->at) < 0) pick = &c;
    memcpy(pick->g, g, 3);
    memcpy(pick->from, from, 3);
    memcpy(pick->key, key, 32);
    pick->epoch = epoch;
    pick->at = now;
    pick->used = true;
}

/* A BOX heard: a group's key, opened with the sender's DM key (so the sender is who it says). For a
 * group this board is in (its members known): only from a member, never an older key; two made at
 * once for one epoch both kept, the greater used, so every member ends on the same. For any other
 * group, or from one not a member yet: a candidate (cand_keep). 1 taken (or kept), 0 the sender's key
 * not here yet (or not now), -1 refused. */
static int box_in(const uint8_t from[3], chat_msg_t &m)
{
    uint8_t g[3], key[32];
    uint16_t ep = 0;
    int d = dm_open(from, true, [&](const uint8_t dk[32]) { return chat_open_box(&m, dk, from, g, &ep, key); });
    if (d == 0) return 0;
    if (d < 0 || !ep) {
        diag("box from %02X%02X%02X: not opened", from[0], from[1], from[2]);
        return -1;
    }
    GKey *k = gk_find(g);
    uint32_t now = millis();
    if (!k || !k->n || !gk_has(*k, from)) {   /* not a group of this board's (yet), or not a member's */
        cand_keep(g, from, ep, key);
        memset(key, 0, sizeof key);
        s_pendKick = true;                     /* (its info may be here already, waiting) */
        return 1;
    }
    bool prevUp = k->prevEpoch && ms_ahead(k->prevUntil, now, PREV_AHEAD_MAX);
    if ((k->epoch == ep && memcmp(k->key, key, 32) == 0) || (prevUp && k->prevEpoch == ep && memcmp(k->prev, key, 32) == 0)) {
        memset(key, 0, sizeof key);
        return 1;   /* had it */
    }
    if ((int16_t)(ep - k->epoch) < 0) {
        memset(key, 0, sizeof key);
        diag("box from %02X%02X%02X: an older key", from[0], from[1], from[2]);
        return -1;
    }
    if (k->pq && k->epoch == ep && memcmp(key, k->key, 32) < 0) {
        memcpy(k->prev, key, 32);   /* the lesser of two made at once: kept a while, not used */
        k->prevEpoch = ep;
        k->prevUntil = now + PREV_MS;
        k->prevPq = true;
    } else {   /* (a key from before here: the one in the box, whatever its epoch) */
        memcpy(k->prev, k->key, 32);
        k->prevEpoch = k->pq ? k->epoch : 0;
        k->prevUntil = now + PREV_MS;
        k->prevPq = k->pq;
        k->pq = true;   /* (opened under a post-quantum key, and a board boxes no other) */
        if (ep != k->epoch) k->stale = false;   /* a newer key: whoever made it made it for the members then */
        k->forN = FOR_UNKNOWN;                   /* (said to whom: its info says, info_in) */
        k->adoptedAt = ms_stamp(now);
        memcpy(k->key, key, 32);
        k->epoch = ep;
    }
    memset(key, 0, sizeof key);
    keys_dirty();
    print_gkey(*k, from);
    s_pendKick = true;
    return 1;
}

/* ------------------------------------------------------------ TALK's voice in a conversation */
int chat_voice_tx(uint8_t ck, const uint8_t to[3], uint8_t vk[32], uint16_t *epoch)
{
    *epoch = 0;
    keys_load();
    if (ck == CHAT_VOICE_DM) {
        uint8_t key[32];
        /* its key being made (ahead of time it mostly is), or its node's key not here (asked for):
         * talk again in a moment; its board did not answer for one (away, or from before): -2 */
        if (!dm_send_key(to, key)) {
            if (!s_pq) return -1;   /* (no memory for post-quantum keys: no DMs) */
            return key_given_up(to, millis(), millis()) ? -2 : 0;
        }
        chat_voice_key(key, vk);
        memset(key, 0, sizeof key);
        return 1;
    }
    if (ck != CHAT_VOICE_GRP) return -1;
    GKey *k = gk_find(to);
    uint8_t self[3];
    meshSelfId(self);
    if (!k || !k->epoch || (k->n && !gk_has(*k, self))) return -1;
    if (k->stale || !k->pq) {                 /* it went to one taken out since, or is from before: a new key first */
        if (!k->n) return -1;
        gk_rekey(*k);
        return 0;
    }
    chat_voice_key(k->key, vk);
    *epoch = k->epoch;
    return 1;
}

int chat_voice_rx(const uint8_t from[3], const uint8_t *body, int len, uint8_t *plain, int cap)
{
    uint8_t ck, to[3], self[3], key[32], vk[32];
    uint16_t epoch;
    if (!chat_voice_peek(body, len, &ck, to, &epoch)) return 0;
    keys_load();
    meshSelfId(self);
    int n = 0;
    if (ck == CHAT_VOICE_DM) {
        if (memcmp(to, self, 3) != 0) return 0;   /* another node's */
        /* (an X25519 the over's first frame, then kept) */
        if (dm_open(from, false, [&](const uint8_t k[32]) {
                chat_voice_key(k, vk);
                n = chat_voice_open(vk, from, body, len, plain, cap);
                return n > 0;
            }) != 1)
            n = 0;
    } else {
        GKey *k = gk_find(to);
        if (!k || !k->epoch || (k->n && !gk_has(*k, from))) return 0;   /* not this board's group, or not a member talking */
        if (k->epoch == epoch) {
            chat_voice_key(k->key, vk);
            n = chat_voice_open(vk, from, body, len, plain, cap);
            if (n && !k->pq) {   /* under the key from before: a member on firmware from before */
                old_board(from);
                n = 0;
            }
        }
        if (!n && k->prevPq && k->prevEpoch == epoch && ms_ahead(k->prevUntil, millis(), PREV_AHEAD_MAX)) {   /* the key before, a moment */
            chat_voice_key(k->prev, vk);
            n = chat_voice_open(vk, from, body, len, plain, cap);
        }
    }
    memset(key, 0, sizeof key);
    memset(vk, 0, sizeof vk);
    return n;
}

/* m's body for conversation c: the fleet's room under the fleet key alone (the mesh seals every
 * frame); a node's and a group's sealed under their own key. 0 with no key yet. */
static int seal_for(const Conv &c, chat_msg_t &m, uint8_t *body, int cap, bool *sealed, bool *waiting = nullptr)
{
    *sealed = false;
    if (waiting) *waiting = false;
    if (c.k == CV_ALL) return chat_build(&m, body, cap);
    uint8_t key[32], self[3];
    uint16_t epoch = 0;
    meshSelfId(self);
    if (c.k == CV_DM) {
        if (!dm_send_key(c.id, key, waiting)) return 0;   /* (waiting: its post-quantum key on its way) */
    } else {
        GKey *k = gk_find(c.id);
        if (!k || !k->epoch) return 0;
        if (k->stale || !k->pq) {   /* one it went to is not in it now, or it is from before: a new key first */
            if (!k->n) return 0;
            gk_rekey(*k);
        }
        memcpy(key, k->key, 32);
        epoch = k->epoch;
    }
    int n = chat_build_sealed(&m, key, epoch, self, body, cap);
    memset(key, 0, sizeof key);
    *sealed = n > 0;
    return n;
}

/* How a group's sealed frame opened (open_in): with the current key, the key before (PREV_MS: what
 * was on its way), or a candidate (s_candHit: an invitation). */
enum { OPEN_NONE, OPEN_CUR, OPEN_PREV, OPEN_CAND };
static int s_openHow, s_candHit = -1;

/* A sealed frame opened with its conversation's key (m.text then its plain bytes): 1 opened, 0 its
 * key not here yet (asked for) or not now, -1 not opened by the key there is. */
static int open_in(const uint8_t from[3], const Conv &c, chat_msg_t &m, uint8_t *plain)
{
    s_openHow = OPEN_NONE;
    s_candHit = -1;
    if (c.k == CV_DM) {
        int r = dm_open(from, true, [&](const uint8_t k[32]) { return chat_open(&m, k, from, plain); });
        s_openHow = r == 1 ? OPEN_CUR : OPEN_NONE;
        return r;
    }
    if (c.k != CV_GRP) return -1;   /* the fleet's room is never sealed so */
    GKey *k = gk_find(c.id);
    if (k && k->epoch == m.epoch && chat_open(&m, k->key, from, plain)) {
        if (!k->pq) {   /* under the key from before: a member on firmware from before */
            old_board(from);
            return -1;
        }
        s_openHow = OPEN_CUR;
        return 1;
    }
    if (k && k->prevPq && k->prevEpoch == m.epoch && ms_ahead(k->prevUntil, millis(), PREV_AHEAD_MAX) && (!k->n || gk_has(*k, from)) &&
        chat_open(&m, k->prev, from, plain)) {
        s_openHow = OPEN_PREV;
        return 1;
    }
    if (m.kind == CHAT_K_INFO && (!k || !k->n))   /* an invitation's: its candidates (never for a group of this board's) */
        for (int i = 0; i < CAND_N; ++i) {
            Cand &cd = s_cand[i];
            if (!cd.used || memcmp(cd.g, c.id, 3) != 0 || cd.epoch != m.epoch || !chat_open(&m, cd.key, from, plain)) continue;
            s_openHow = OPEN_CAND;
            s_candHit = i;
            return 1;
        }
    if (k && k->n && (int16_t)(m.epoch - k->epoch) < 0) return -1;   /* an older key's: gone */
    /* a newer key (or the other made at once) not here: in the group, the sender's boxes again;
     * not in it, the box may be on its way (an invitation), else it was never this board's */
    if (in_group(c.id)) {
        key_need(from);
        if (k && k->n && !gk_has(*k, from)) {   /* (a sender this board does not know as a member: a member asked too) */
            uint8_t self[3];
            meshSelfId(self);
            for (int j = 0; j < k->n; ++j)
                if (memcmp(k->members[j], self, 3) != 0) {
                    key_need(k->members[j]);
                    break;
                }
        }
    }
    return 0;
}

/* A group's info opened with a candidate's key: an invitation when it lists this board and the box's
 * sender and says it is from that sender (a box's sender is who it says: its DM key). */
static bool cand_ok(const uint8_t *nodeId, const chat_msg_t &m)
{
    if (s_candHit < 0) return false;
    chat_info_t i;
    if (!chat_info_parse((const uint8_t *)m.text, m.textLen, &i)) return false;
    uint8_t self[3];
    meshSelfId(self);
    const Cand &cd = s_cand[s_candHit];
    return chat_info_has(&i, self) && chat_info_has(&i, cd.from) && memcmp(nodeId, cd.from, 3) == 0;
}

/* A sealed message whose key is on its way: kept a while (copies once) and tried again when a key
 * comes. One of this board's conversations (side false) has its own places; a group's invitation
 * or a node not known yet (side) has two of its own, so they cannot push the others out. Its own
 * time is kept through every try. */
static void pend_keep(const uint8_t from[3], const uint8_t *body, uint8_t len, bool side)
{
    if (len > CHAT_BODY_MAX) return;
    if (!s_pend) s_pend = (Pend *)big((PEND_N + SIDE_N) * sizeof(Pend));
    if (!s_pend) return;
    uint32_t now = millis(), at = s_pendAt ? s_pendAt : now;
    if (now - at > PEND_MS) return;
    int a = side ? PEND_N : 0, b = side ? PEND_N + SIDE_N : PEND_N;
    Pend *pick = nullptr;
    for (int i = 0; i < PEND_N + SIDE_N; ++i)   /* (a copy, in either place: kept already) */
        if (s_pend[i].len && memcmp(s_pend[i].from, from, 3) == 0 && memcmp(s_pend[i].body + 1, body + 1, 4) == 0) return;
    for (int i = a; i < b; ++i) {
        Pend &p = s_pend[i];
        if (!pick) pick = &p;
        else if (pick->len && (!p.len || (int32_t)(p.at - pick->at) < 0)) pick = &p;
    }
    memcpy(pick->from, from, 3);
    memcpy(pick->body, body, len);
    pick->len = len;
    pick->at = at;
}

static void pend_service(uint32_t now)
{
    if (!s_pendKick || !s_pend) return;
    s_pendKick = false;
    for (int i = 0; i < PEND_N + SIDE_N; ++i) {
        Pend &p = s_pend[i];
        if (!p.len) continue;
        uint8_t len = p.len, from[3], b[CHAT_BODY_MAX];
        p.len = 0;
        if (now - p.at > PEND_MS) continue;
        memcpy(from, p.from, 3);
        memcpy(b, p.body, len);
        s_pendAt = p.at;
        meshOnChat(from, b, len);   /* no key yet: kept again, with its own time */
        s_pendAt = 0;
    }
}

/* The DMs' post-quantum keys made ahead of time (chat_pq_prekey), so a message, a group's box or an
 * over goes at once: with each board whose key is here and that the mesh hears now, one exchange
 * at a time, PREKEY_GAP_MS apart at least, and only while the radio has nothing of its own to do (no
 * voice on the air, no picture going or coming, room in the queue). A board that did not answer
 * (from before ML-KEM, or away) is asked again only after it restarts, or comes back after a while. */
#define PREKEY_GAP_MS 3000
#define PREKEY_HEARD_MS 10000   /* "heard now": a frame of its within this (it says itself every 1.5 s) */
static void prekey_service(uint32_t now)
{
    static uint32_t lastAt;
    static int next;
    if (!s_pq || !s_peers) return;
    if (lastAt && now - lastAt < PREKEY_GAP_MS) return;
    lastAt = ms_stamp(now);
    bool idle = !chat_wants_air() && !talk_voice_air() && out_free_n() >= 2;
    for (int n = 0; n < CHAT_PEERS; ++n) {
        int i = (next + n) % CHAT_PEERS;
        const chat_peer_t &p = s_peers->p[i];
        if (!p.used || p.changed || !meshNodeHeard(p.id, PREKEY_HEARD_MS)) continue;
        if (!idle) chat_pq_heard(s_pq, p.id, now);   /* (busy: only that it is here) */
        else if (chat_pq_prekey(s_pq, p.id, now)) {
            next = (i + 1) % CHAT_PEERS;   /* one begun: the next board's turn after it */
            idle = false;
        }
    }
}

/* mesh.cpp: a node heard under a newer boot than before (it restarted): its DM's post-quantum keys
 * went with it (RAM only), so this board's go too, and new ones are made at once (prekey_service). */
void meshOnPeerRestart(const uint8_t *nodeId)
{
    if (s_pq) chat_pq_restarted(s_pq, nodeId, millis());
    chat_peer_t *p = s_peers ? chat_peer_find(s_peers, nodeId) : nullptr;
    if (p && p->saidOld) {   /* firmware from before, maybe updated: its KEY asked for again */
        p->saidOld = false;
        key_need(nodeId);
    }
}

static void keys_service(uint32_t now)
{
    s_xLeft = X_PER_PASS;
    if (!talk_mesh_up()) return;
    keys_load();
    if (!s_haveId) return;
    if (!s_pqSeedHave) pq_identity(nullptr);   /* (before the first KEY: it says the identity's hash) */
    if (!s_announceAt || now - s_announceAt >= KEY_ANNOUNCE_MS) {
        bool first = !s_announceAt;
        s_announceAt = ms_stamp(now);
        key_frame(nullptr, false);            /* this board's key to every node */
        if (first) key_frame(nullptr, true);  /* and, once at the start, every node's */
    }
    if (s_keysDirty && now - s_dirtyAt >= SAVE_MS) keys_save_now();
    if (s_pq) chat_pq_service(s_pq, now);
    prekey_service(now);
    box_service(now);
    pend_service(now);
}

/* A receipt (a report) from by for message k of this board's: in a DM only from its node, in a
 * group with a key only from a member (anyone can claim an id: a forged receipt would end the
 * retries). */
static bool receipt_ok(const ChatKept &k, const uint8_t by[3])
{
    if (k.c.k == CV_DM) return memcmp(k.c.id, by, 3) == 0;
    if (k.c.k == CV_GRP) {
        GKey *g = gk_find(k.c.id);
        return !g || !g->n || gk_has(*g, by);
    }
    return true;
}

/* How many receipts end the copies of message k of this board's: a DM's, its node's; a group's,
 * its members' but this board's (one, when this board does not know them); the fleet's, the nodes
 * the mesh hears now (one at least). CHAT_ACKS at most: the receipts a message keeps. */
static int receipts_wanted(const ChatKept &k)
{
    int n = 1;
    if (k.c.k == CV_GRP) {
        GKey *g = gk_find(k.c.id);
        if (g && g->n) {
            uint8_t self[3];
            meshSelfId(self);
            n = g->n - (gk_has(*g, self) ? 1 : 0);
        }
    } else if (k.c.k == CV_ALL) {
        n = meshNodeCount();
    }
    return n < 1 ? 1 : n > CHAT_ACKS ? CHAT_ACKS : n;
}

/* ---- the picture being sent ---- */

static void pic_service(uint32_t now)
{
    PicOut &p = s_po;
    if (!p.sending) return;
    if (p.waitKey) {   /* its DM's post-quantum key being made */
        bool waiting = false;
        if (dm_send_key(p.c.id, p.key, &waiting)) {
            p.waitKey = false;
            p.roundAt = now;
            diag("pic %lu: its key made", (unsigned long)p.mid);
            return;
        }
        const char *why = waiting ? key_given_up(p.c.id, p.waitAt, now) : "late";
        if (!why) return;
        p.waitKey = false;
        p.sending = false;
        p.endedAt = ms_stamp(now);
        ChatKept *k = kept_mine(p.mid);
        if (k) {
            k->tries = TEXT_RETRIES;
            k->failed = kept_failed_code(why);
        }
        note(p.c.id, why, "pic", p.mid);   /* (not sent: the app says why) */
        return;
    }
    if (talk_voice_air()) return;   /* an over on the air: the voice first */
    if (p.cursor < p.n) {
        for (int sent = 0; sent < 2 && p.cursor < p.n;) {
            if (!chat_bit(p.want, p.cursor)) {
                p.cursor++;
                continue;
            }
            if ((int32_t)(now - p.lastSent) < s_picGap) return;
            uint8_t b[CHAT_BODY_MAX];
            int off = p.cursor * CHAT_PIECE, len = p.size - off < CHAT_PIECE ? p.size - off : CHAT_PIECE;
            chat_msg_t head = {};
            conv_head(p.c, head);
            head.mid = p.mid;
            head.timer = p.timer;
            uint8_t self[3];
            meshSelfId(self);
            int bl = p.sealed ? chat_build_piece_sealed(&head, p.key, p.epoch, self, p.cursor, p.n, p.buf + off, len, b, sizeof b)
                              : chat_build_piece(&head, p.cursor, p.n, p.buf + off, len, b, sizeof b);
            if (!bl || !meshSendChat(b, (uint8_t)bl, p.ttl)) return;   /* the queue full: the next pass */
            p.lastSent = now;
            p.cursor++;
            sent++;
        }
        if (p.cursor >= p.n && p.pass + 1 < p.passes) {
            p.pass++;   /* the round's pieces once more */
            p.cursor = 0;
            return;
        }
        if (p.cursor >= p.n) {
            p.round++;
            p.waitUntil = now + PIC_WAIT_MS;
            diag("pic %lu round %u sent: %d pieces, %lu ms", (unsigned long)p.mid, p.round, chat_bits_count(p.want, p.n),
                 (unsigned long)(now - p.roundAt));
        }
        return;
    }
    if ((int32_t)(now - p.waitUntil) < 0) return;
    if (chat_bits_count(p.next, p.n) && p.round < PIC_ROUNDS) {
        memcpy(p.want, p.next, CHAT_BITS);   /* the pieces the reports asked for, again */
        memset(p.next, 0, CHAT_BITS);
        p.cursor = 0;
        p.pass = 0;
        p.passes = chat_bits_count(p.want, p.n) <= PIC_TWICE ? 2 : 1;
        p.roundAt = now;
        return;
    }
    p.sending = false;
    p.endedAt = ms_stamp(now);
    ChatKept *k = kept_mine(p.mid);
    Serial.printf("CHATPICST {\"mid\":%lu,\"rounds\":%u,\"acks\":%u}\n", (unsigned long)p.mid, p.round, k ? k->ackN : 0);
}

/* A report on the picture being sent (or just sent): what it lacks goes in the next round. */
static void pic_report(const chat_msg_t &m, const uint8_t from[3])
{
    PicOut &p = s_po;
    if (chat_bits_count(m.have, m.n) == m.n) {
        acked(m.mid, from);   /* (an earlier picture's too) */
        return;
    }
    if (!p.buf || p.mid != m.mid || p.n != m.n) return;
    ChatKept probe = {};
    probe.c = p.c;
    if (p.sealed && !receipt_ok(probe, from)) return;   /* (rounds asked for only by whom it is for) */
    uint8_t lacks[CHAT_BITS] = {};
    int lack = chat_bits_want(lacks, m.have, m.n);
    bool roundGoing = p.sending && p.cursor < p.n;
    for (int i = 0; i < CHAT_BITS; ++i) p.next[i] |= roundGoing ? (uint8_t)(lacks[i] & ~p.want[i]) : lacks[i];
    diag("pic %lu report from %02X%02X%02X: %d of %u missing", (unsigned long)m.mid, from[0], from[1], from[2], lack, m.n);
    uint32_t now = millis();
    if (p.sending && !roundGoing) {
        uint32_t soon = now + (p.c.k == CV_DM ? 30 : 400);   /* one node: at once; more: their reports too */
        if ((int32_t)(soon - p.waitUntil) < 0) p.waitUntil = soon;
    }
    if (!p.sending && p.endedAt && now - p.endedAt < PIC_LATE_MS && p.round < 2 * PIC_ROUNDS) {
        p.sending = true;   /* a late report: one more round for it */
        p.cursor = p.n;
        p.waitUntil = now;
    }
}

/* ---- pictures coming in ---- */

static PicIn *pic_slot(const uint8_t from[3], const chat_msg_t &m)
{
    for (auto &s : s_pi)
        if (s.used && chat_pic_of(&s.r, from, &m)) return &s;
    PicIn *pick = nullptr;
    for (auto &s : s_pi)   /* a free slot, else the oldest whole one not being printed, else the oldest */
        if (!s.used) {
            pick = &s;
            break;
        }
    if (!pick)
        for (auto &s : s_pi)
            if (s.done && s.outOff < 0 && (!pick || (int32_t)(s.lastAt - pick->lastAt) < 0)) pick = &s;
    if (!pick)
        for (auto &s : s_pi)
            if (!pick || (int32_t)(s.lastAt - pick->lastAt) < 0) pick = &s;
    if (!pick->r.buf) pick->r.buf = (uint8_t *)big(CHAT_PIC_MAX);
    if (!pick->r.buf) return nullptr;
    chat_pic_start(&pick->r, from, &m);
    pick->used = true;
    pick->done = pick->old = false;
    pick->sealed = m.sealed;
    pick->outOff = -1;
    pick->reportAt = pick->receiptAt = 0;
    pick->lastAt = millis();
    pick->rssi = 0;
    return pick;
}

static void pic_piece(const chat_msg_t &m, const uint8_t from[3])
{
    uint32_t now = millis();
    PicIn *s = pic_slot(from, m);
    if (!s) return;
    if (s->sealed != m.sealed) return;   /* a picture's pieces are all sealed, or none */
    if (s->done) {
        /* whole here already: a round for someone else, or our receipt was lost */
        if (now - s->receiptAt > 1000) {
            report(s->r.mid, s->r.from, s->r.n, s->r.have, 1);
            s->receiptAt = now;
        }
        return;
    }
    if (!chat_pic_put(&s->r, &m)) return;
    s->lastAt = now;
    s->rssi = meshRxRssi();
    s->reportAt = now + PIC_QUIET_MS + esp_random() % 200;
    if (!chat_pic_done(&s->r)) return;
    s->done = true;
    s->receiptAt = s->doneAt = now;
    report(s->r.mid, s->r.from, s->r.n, s->r.have, 3);   /* the receipt */
    s->outOff = 0;                                        /* to the app, a line at a time */
    s->stallAt = now;
    talk_chirp_chat();
}

static Conv pic_conv(const chat_pic_t &r)
{
    Conv c = {};
    c.k = r.dm ? CV_DM : r.grp ? CV_GRP : CV_ALL;
    if (c.k != CV_ALL) memcpy(c.id, r.to, 3);
    return c;
}

static void pic_in_service(uint32_t now)
{
    for (auto &s : s_pi) {
        if (!s.used || s.done) continue;
        if (now - s.lastAt > PIC_GIVE_UP_MS) {
            char from[7], to[40];
            hex_id(s.r.from, from);
            conv_fields(pic_conv(s.r), to, sizeof to);
            Serial.printf("CHATPIC {\"from\":\"%s\",%s,\"mid\":%lu,\"n\":%u,\"lost\":1,\"had\":%d}\n", from, to,
                          (unsigned long)s.r.mid, s.r.n, chat_bits_count(s.r.have, s.r.n));
            memset(s.r.buf, 0, CHAT_PIC_MAX);   /* what came of it goes too */
            s.used = false;
            continue;
        }
        if ((int32_t)(now - s.reportAt) < 0) continue;
        report(s.r.mid, s.r.from, s.r.n, s.r.have, 2);    /* what is missing, to the sender */
        diag("pic %lu reported: %d of %u had", (unsigned long)s.r.mid, chat_bits_count(s.r.have, s.r.n), s.r.n);
        s.reportAt = now + PIC_AGAIN_MS + esp_random() % 400;
    }
}

/* Whether a line of n bytes goes now: the phone's link has room for it whole (a full Bluetooth
 * queue drops the line), USB too, or USB has been full a while (a port open with no reader). */
static bool line_room(size_t n, uint32_t &stallAt, uint32_t now)
{
    if (rb_pace_up(RBM_SRC_BLE) && !rb_pace_room(RBM_SRC_BLE, n)) return false;
    if (rb_pace_up(RBM_SRC_USB) && rb_out_usb_room() < n + 512 && now - stallAt < 2000) return false;
    stallAt = now;
    return true;
}

/* A whole picture to the app: CHATPICD lines of its bytes, then its CHATPIC line. */
static void pic_print_service(uint32_t now)
{
    static char line[96 + PIC_LINE * 4 / 3 + 8];
    for (auto &s : s_pi) {
        if (!s.used || !s.done || s.outOff < 0) continue;
        int size = chat_pic_size(&s.r), budget = 4096;
        char from[7];
        hex_id(s.r.from, from);
        while (budget > 0) {
            if (s.outOff >= size) {
                ChatKept *k = nullptr;
                if (!s.old)
                    k = keep(s.r.from, pic_conv(s.r), s.r.mid, CHAT_K_PIECE, false, s.rssi, s.r.timer, nullptr, size, s.r.n, true, s.sealed);
                if (k) print_line(*k, false);
                else {
                    ChatKept again = {};
                    memcpy(again.from, s.r.from, 3);
                    again.c = pic_conv(s.r);
                    again.mid = s.r.mid;
                    again.kind = CHAT_K_PIECE;
                    again.n = s.r.n;
                    again.len = (uint16_t)size;
                    again.rssi = s.rssi;
                    again.timer = s.r.timer;
                    again.sealed = s.sealed ? 1 : 0;
                    print_line(again, true);
                }
                s.outOff = -1;
                break;
            }
            int len = size - s.outOff < PIC_LINE ? size - s.outOff : PIC_LINE;
            int head = snprintf(line, sizeof line, "CHATPICD {\"from\":\"%s\",\"mid\":%lu,\"o\":%d,\"b\":\"", from,
                                (unsigned long)s.r.mid, s.outOff);
            if (!line_room((size_t)head + len * 4 / 3 + 8, s.stallAt, now)) break;
            size_t w = 0;
            mbedtls_base64_encode((unsigned char *)line + head, sizeof line - head - 4, &w, s.r.buf + s.outOff, (size_t)len);
            memcpy(line + head + w, "\"}\n", 4);
            Serial.write((const uint8_t *)line, head + w + 3);
            s.outOff += len;
            budget -= (int)(head + w + 3);
        }
    }
}

/* ---- the disappearing timers: what this board keeps goes at its time ---- */

static void expiry_service(uint32_t now)
{
    for (int i = 0; s_kept && i < s_keptN; ++i) {
        ChatKept &k = s_kept[i];
        if (k.gone || !k.timer || now - k.at < chat_timer_s(k.timer) * 1000UL) continue;
        memset(k.text, 0, sizeof k.text);
        k.len = 0;
        k.gone = 1;
    }
    for (auto &s : s_pi) {
        if (!s.used || !s.done || !s.r.timer || s.outOff >= 0 || now - s.doneAt < chat_timer_s(s.r.timer) * 1000UL) continue;
        memset(s.r.buf, 0, CHAT_PIC_MAX);
        s.used = false;
    }
    PicOut &p = s_po;
    if (!p.sending && p.endedAt && now - p.endedAt >= PIC_LATE_MS) memset(p.key, 0, sizeof p.key);   /* (no late round any more: its key goes) */
    if (p.buf && !p.sending && p.timer && p.endedAt && now - p.endedAt >= chat_timer_s(p.timer) * 1000UL) {
        memset(p.buf, 0, CHAT_PIC_MAX);
        p.endedAt = 0;
        p.size = 0;
    }
}

/* ---- the mesh ---- */

static void text_again(const uint8_t *nodeId, uint32_t mid);

/* A conversation's info heard (or this board's own: mine): a group's says who is in it (this board
 * too, or no more); the app is told (CHATINFO) when this board is, or was, in it, or it is the
 * fleet's or its own.
 *   - an invitation (opened with a candidate's key, cand_ok passed): the group's key and members taken;
 *   - a group of this board's (sealed under its key: meshOnChat): from a member, a version not older
 *     than the last (the same version twice, or two changes crossed: who is in both, so one taken
 *     out stays out); who the key was said to grows by its members, and a key one of them is no
 *     longer in the group with is stale (gk_check_taint). A leave (its sender not in it) and a
 *     removal heard under an old key this board knows nothing of are stale too: a board that changes
 *     a group and stays in it makes a new key first (members_update); one that leaves makes none.
 *   - a group with no key here: as boards before keys did (in it when it lists this board). */
static void info_in(const uint8_t *nodeId, const chat_msg_t &m, const Conv &c, bool mine, bool sealed, int how)
{
    chat_info_t i;
    if (!chat_info_parse((const uint8_t *)m.text, m.textLen, &i)) return;
    uint8_t self[3];
    meshSelfId(self);
    bool show = c.k != CV_GRP, listed = chat_info_has(&i, self);
    if (c.k == CV_GRP) {
        GKey *k = gk_find(c.id);
        bool was = in_group(c.id);
        if (mine) {
            if (listed) group_join(c.id);
            else if (was) group_leave(c.id);
            show = true;
        } else if (how == OPEN_CAND) {
            Cand &cd = s_cand[s_candHit];
            if (!k) k = gk_new(c.id);
            if (!k || !group_join(c.id)) {
                if (k && !k->n) gk_forget(c.id);
                return;
            }
            memcpy(k->key, cd.key, 32);
            k->epoch = cd.epoch;
            k->stale = false;
            k->pq = true;   /* (its box opened under a post-quantum key: dm_open takes no other) */
            k->prevPq = false;
            k->prevEpoch = 0;
            k->n = i.n;
            memcpy(k->members, i.members, (size_t)(3 * i.n));
            k->ver = i.ver;
            k->forN = 0;
            gk_said_to(*k, i.members, i.n);
            k->adoptedAt = ms_stamp(millis());
            uint8_t from[3];
            memcpy(from, cd.from, 3);
            for (auto &x : s_cand)
                if (x.used && memcmp(x.g, c.id, 3) == 0) {
                    memset(x.key, 0, 32);
                    x.used = false;
                }
            keys_dirty();
            print_gkey(*k, from);
            diag("g%02X%02X%02X: in it (invited by %02X%02X%02X)", c.id[0], c.id[1], c.id[2], from[0], from[1], from[2]);
            show = true;
        } else if (k) {
            if (k->n && !gk_has(*k, nodeId)) {
                diag("info for g%02X%02X%02X from %02X%02X%02X: not a member", c.id[0], c.id[1], c.id[2], nodeId[0], nodeId[1], nodeId[2]);
                return;
            }
            int16_t dv = (int16_t)(i.ver - k->ver);
            if (k->n && dv < 0) return;   /* an older one (a replay, or one this board has heard the next of) */
            uint8_t nm[CHAT_MEMBERS_MAX][3];
            int nn = 0;
            for (int j = 0; j < i.n; ++j)
                if (!k->n || dv > 0 || gk_has(*k, i.members[j])) memcpy(nm[nn++], i.members[j], 3);
            bool removes = false;
            for (int j = 0; j < k->n; ++j)
                if (!ids_has(nm, nn, k->members[j])) removes = true;
            bool leave = removes && !chat_info_has(&i, nodeId) && gk_has(*k, nodeId);
            bool unknown = k->forN == FOR_UNKNOWN;
            if (unknown && removes && millis() - k->adoptedAt > 30000) {
                /* someone taken out, heard under a key this board does not know who was given: they may have it */
                gk_said_to(*k, k->members, k->n);
            }
            gk_said_to(*k, i.members, i.n);   /* (the key it came under was said to them) */
            if (removes || nn != k->n || memcmp(nm, k->members, (size_t)(3 * nn)) != 0 || dv > 0) keys_dirty();
            k->n = (uint8_t)nn;
            memcpy(k->members, nm, (size_t)(3 * nn));
            if (dv > 0) k->ver = i.ver;
            if (leave) k->stale = true;
            gk_check_taint(*k);
            listed = gk_has(*k, self);
            if (listed && !was) group_join(c.id);
            if (!listed) {
                if (was) group_leave(c.id);
                gk_forget(c.id);   /* out of it: its key goes */
            }
            show = was || listed;
        } else {
            return;   /* sealed with no key here and no invitation: never this board's (an unsealed one never gets here) */
        }
    }
    if (show) keep(nodeId, c, m.mid, CHAT_K_INFO, mine, mine ? 0 : meshRxRssi(), 0, m.text, m.textLen, 0, false, sealed);
}

/* mesh.cpp: a CHAT frame heard (and opened: the seal checked). Copies, and messages for another
 * node or a group this board is not in, stop here; the mesh carries the frame on either way. */
void meshOnChat(const uint8_t *nodeId, const uint8_t *body, uint8_t len)
{
    if (len > CHAT_HDR_LEN && (body[0] >> 4) == CHAT_WIRE_VER && (body[0] & CHAT_F_EXT) && (body[CHAT_HDR_LEN] & CHAT_X_KEX)) {
        keys_load();   /* a DM's post-quantum key exchange (chat_pq.h): to this board, or carried on */
        if (s_pq) chat_pq_in(s_pq, nodeId, body, len, millis());
        return;
    }
    chat_msg_t m;
    if (!chat_parse(body, len, &m)) return;
    keys_load();   /* (the keys a conversation of its own has decide what is taken) */
    uint8_t self[3];
    meshSelfId(self);
    if (memcmp(nodeId, self, 3) == 0) return;
    bool dm = (m.flags & CHAT_F_DM) != 0;
    if (dm && memcmp(m.to, self, 3) != 0) return;
    if (m.kind == CHAT_K_REPORT) {
        if (m.n == 0) acked(m.mid, nodeId);   /* a text's (or an info's) receipt */
        else pic_report(m, nodeId);
        return;
    }
    if (m.kind == CHAT_K_KEY) {
        key_in(nodeId, m);
        return;
    }
    if (m.kind == CHAT_K_BOX) {
        if (box_in(nodeId, m) == 0) pend_keep(nodeId, body, len, !(s_peers && chat_peer_find(s_peers, nodeId)));
        return;
    }
    Conv c = conv_of(m);
    /* a group's: only while in it (its info may be the one that puts this board in it) */
    if (c.k == CV_GRP && m.kind != CHAT_K_INFO && !in_group(c.id)) return;
    /* a DM's or a group's takes nothing that is not sealed under its own post-quantum key: a board of
     * the fleet that is not in it cannot slip a message (or a group's members) in, and a board from
     * before keys gets nothing through (said to the app when it was for this board) */
    if (!m.sealed && c.k != CV_ALL) {
        bool mine = c.k == CV_DM || m.kind != CHAT_K_INFO;
        if (!mine) {
            chat_info_t i;
            mine = chat_info_parse((const uint8_t *)m.text, m.textLen, &i) && chat_info_has(&i, self);
        }
        if (mine) old_board(nodeId);
        else diag("from %02X%02X%02X: not sealed: dropped", nodeId[0], nodeId[1], nodeId[2]);
        return;
    }
    static uint8_t plain[CHAT_TEXT_MAX];
    int how = OPEN_NONE;
    if (m.sealed) {
        int r = open_in(nodeId, c, m, plain);
        if (r == 0 && m.kind != CHAT_K_PIECE) {   /* (a picture's lost pieces come again) */
            bool ours = c.k == CV_DM ? (s_peers && chat_peer_find(s_peers, nodeId)) : gk_find(c.id) != nullptr;
            pend_keep(nodeId, body, len, !ours);
        }
        if (r <= 0) {
            if (r < 0) diag("from %02X%02X%02X: sealed, not opened", nodeId[0], nodeId[1], nodeId[2]);
            return;
        }
        how = s_openHow;
        if (m.kind == CHAT_K_INFO && how == OPEN_PREV) return;   /* (never applied: one taken out has that key; not seen either:
                                                                  * its copy under the new key still counts) */
        if (m.kind == CHAT_K_INFO && how == OPEN_CAND && !cand_ok(nodeId, m)) {
            pend_keep(nodeId, body, len, true);   /* not this candidate's invitation: another box may open it */
            return;
        }
    }
    if (m.kind == CHAT_K_PIECE) {
        pic_piece(m, nodeId);
        return;
    }
    if (m.kind == CHAT_K_TEXT && !chat_utf8_ok(m.text, m.textLen)) return;
    if (!chat_seen_first(m.sealed ? &s_seenSealed : &s_seenOpen, nodeId, m.mid, chat_conv_tag(&m))) {
        text_again(nodeId, m.mid);
        return;
    }
    if (m.kind == CHAT_K_INFO) info_in(nodeId, m, c, false, m.sealed, how);
    else keep(nodeId, c, m.mid, CHAT_K_TEXT, false, meshRxRssi(), m.timer, m.text, m.textLen, 0, false, m.sealed);
    report(m.mid, nodeId, 0, nullptr, 2);   /* the receipt */
    ChatRcpt &rc = s_rc[s_rcNext];
    s_rcNext = (s_rcNext + 1) % 8;
    memcpy(rc.id, nodeId, 3);
    rc.mid = m.mid;
    rc.at = millis();
    if (m.kind == CHAT_K_TEXT) talk_chirp_chat();
}

/* A text heard again: a copy (let go), or the sender trying again for want of our receipt. */
static void text_again(const uint8_t *nodeId, uint32_t mid)
{
    uint32_t now = millis();
    for (auto &rc : s_rc) {
        if (rc.mid != mid || memcmp(rc.id, nodeId, 3) != 0) continue;
        if (now - rc.at > 2500) {   /* past its own copies: a retry */
            rc.at = now;
            report(mid, nodeId, 0, nullptr, 2);
        }
        return;
    }
}

/* A text's (or an info's) copies of this board's going out, or gone out less than RCPT_WAIT_MS ago,
 * and its receipts not all in: they come back then. A board whose own BLE scan has its radio (the
 * OUI SPY's: FOXHUNTER asks for 81 % of it) heard 2 receipts of 9 on the bench (2026-12-04), and
 * its texts said not delivered when they had been. Meanwhile a scan on this radio looks only now
 * and then (rb_scan.cpp: the hunt still hears, less often, for a second or two). */
#define RCPT_WAIT_MS 800
static bool rcpt_air(const ChatOut &o, uint32_t now)
{
    if (!o.len || !o.mid || !o.gap || o.boxWait) return false;   /* (a group's info held for its boxes: not going yet) */
    ChatKept *k = kept_mine(o.mid);
    if (!k || k->ackN >= receipts_wanted(*k)) return false;   /* (all in: out_done ended its copies) */
    if (o.sent < o.copies) return true;
    uint32_t last = o.first + o.at[0] + (uint32_t)(o.sent ? o.sent - 1 : 0) * o.gap;
    return (int32_t)(now - last) < (int32_t)RCPT_WAIT_MS;
}

bool chat_wants_air(void)
{
    uint32_t now = millis();
    if (s_po.sending) return true;
    if (s_pq && chat_pq_busy(s_pq)) return true;   /* (a post-quantum key being made: its pieces come and go) */
    for (auto &s : s_pi)
        if (s.used && !s.done && now - s.lastAt < 4000) return true;
    return false;
}

bool chat_rcpt_wait(void)
{
    uint32_t now = millis();
    for (auto &o : s_out)
        if (rcpt_air(o, now)) return true;
    return false;
}

/* This node's texts and infos that nobody has said they have: their copies once more, twice at
 * most. */
static void text_retry_service(uint32_t now)
{
    for (int i = 0; s_kept && i < s_keptN; ++i) {
        ChatKept &k = s_kept[i];
        if (k.wait) {   /* not sent yet: its DM's post-quantum key being made */
            if (k.gone || !k.mine) {
                k.wait = 0;
                continue;
            }
            const char *why = key_given_up(k.c.id, k.at, now);
            if (why) {
                k.wait = 0;
                k.tries = TEXT_RETRIES;
                k.failed = kept_failed_code(why);
                note(k.c.id, why, "mid", k.mid);   /* (not sent: the app says why) */
                continue;
            }
            if (!out_free()) return;
            chat_msg_t m = {};
            conv_head(k.c, m);
            m.mid = k.mid;
            m.kind = k.kind;
            m.timer = k.kind == CHAT_K_TEXT ? k.timer : 0;
            m.text = k.text;
            m.textLen = k.len;
            uint8_t body[CHAT_BODY_MAX];
            bool sealed = false;
            int len = seal_for(k.c, m, body, sizeof body, &sealed);
            if (!len || !out_text(body, len, 0, k.mid)) continue;   /* (still on its way, or busy: the next pass) */
            k.wait = 0;
            k.sealed = 1;
            k.sentAt = now;
            meshHoldRadio(TEXT_SPAN + 2500);
            diag("msg %lu: its key made, sent", (unsigned long)k.mid);
            continue;
        }
        if (!k.mine || k.gone || k.kind == CHAT_K_PIECE || k.ackN || k.tries >= TEXT_RETRIES || now - k.sentAt < TEXT_RETRY_MS)
            continue;
        if (out_held(k.mid)) continue;   /* an info still held for its boxes: its first copies not gone yet */
        if (!out_free()) return;   /* busy: the next pass (nothing sealed again for nothing) */
        chat_msg_t m = {};
        conv_head(k.c, m);
        m.mid = k.mid;
        m.kind = k.kind;
        m.timer = k.kind == CHAT_K_TEXT ? k.timer : 0;
        m.text = k.text;
        m.textLen = k.len;
        uint8_t body[CHAT_BODY_MAX];
        bool sealed = false;
        /* a DM's or a group's sealed again under its key now (a new one made since, or its first) */
        bool waiting = false;
        int len = seal_for(k.c, m, body, sizeof body, &sealed, &waiting);
        if (!len && waiting && now - k.sentAt < KEY_WAIT_MS && !key_given_up(k.c.id, now, now)) continue;   /* its key being made again */
        if (sealed) k.sealed = 1;
        if (!len) {
            k.tries = TEXT_RETRIES;   /* its key gone (a group left, a node's key changed, none made in time): no more */
            continue;
        }
        if (!out_text(body, len, 0, k.mid)) continue;   /* busy: the next pass */
        k.tries++;
        k.sentAt = now;
        meshHoldRadio(TEXT_SPAN + 2500);   /* on the channel for its copies and the receipts */
        diag("msg %lu again (%u)", (unsigned long)k.mid, k.tries);
    }
}

void chat_service(void)
{
    uint32_t now = millis();
    /* a picture going out or coming in: the radio stays on the mesh's channel (no visits away,
     * no BLE scan on it: talk_wants_air) */
    static uint32_t holdAt;
    if (chat_wants_air() && now - holdAt >= 400) {
        holdAt = now;
        meshHoldRadio(HOLD_MS);
    }
    keys_service(now);
    text_retry_service(now);
    out_service(now);
    pic_service(now);
    pic_in_service(now);
    pic_print_service(now);
    static uint32_t expAt;
    if (now - expAt >= 1000) {
        expAt = now;
        expiry_service(now);
    }
}

/* ---- the console ---- */

static bool hex3(const String &s, uint8_t out[3])
{
    if (s.length() != 6) return false;
    for (int i = 0; i < 3; ++i) {
        char *end = nullptr;
        char two[3] = { s[2 * i], s[2 * i + 1], 0 };
        long v = strtol(two, &end, 16);
        if (*end) return false;
        out[i] = (uint8_t)v;
    }
    return true;
}

/* "all" (or "*"), a node's six-digit id, or "g" and a group's: the conversation. */
static bool who(const String &s, Conv &c)
{
    memset(&c, 0, sizeof c);
    if (s.equalsIgnoreCase("all") || s == "*") {
        c.k = CV_ALL;
        return true;
    }
    if (s.length() == 7 && (s[0] == 'g' || s[0] == 'G')) {
        c.k = CV_GRP;
        return hex3(s.substring(1), c.id);
    }
    c.k = CV_DM;
    return hex3(s, c.id);
}

/* A trailing "!" (an app that knows keys of a conversation's own marks its messages so; every DM and
 * group message is sealed now, whatever the app): taken off s, true when it was there. */
static bool strict_mark(String &s)
{
    s.trim();
    if (!s.endsWith("!")) return false;
    s = s.substring(0, s.length() - 1);
    s.trim();
    return true;
}

/* A timer's code as an argument ("" off). */
static bool timer_arg(const String &s, uint8_t &t)
{
    if (s.length() == 0) {
        t = 0;
        return true;
    }
    if (s.length() != 1 || s[0] < '0' || s[0] > '0' + CHAT_TIMER_MAX) return false;
    t = (uint8_t)(s[0] - '0');
    return true;
}

static void list_all(void)
{
    for (int i = 0; s_kept && i < s_keptN; ++i) {
        const ChatKept &k = s_kept[(s_keptNext - s_keptN + i + CHAT_KEEP) % CHAT_KEEP];
        if (k.gone) continue;
        print_line(k, true);
        for (int a = 0; a < k.ackN; ++a) print_ack(k.mid, k.ack[a]);
    }
    Serial.printf("OK chat list %d\n", s_kept ? s_keptN : 0);
}

/* This board's key ("me"), the boards' keys it has (ok, or changed: not used until trusted) and
 * the groups' keys (their epochs): CHATKEY and CHATGKEY lines, then OK. */
static void list_keys(void)
{
    keys_load();
    uint8_t self[3];
    meshSelfId(self);
    if (s_haveId) print_key(self, s_pk, s_pq ? chat_pq_identity_hash(s_pq) : nullptr, nullptr, nullptr, s_keysKept ? "me" : "me-unsaved");
    int np = 0, ng = 0;
    for (int i = 0; s_peers && i < CHAT_PEERS; ++i) {
        const chat_peer_t &p = s_peers->p[i];
        if (!p.used) continue;
        print_peer(p.id, "ok");
        np++;
    }
    for (int i = 0; s_gk && i < CHAT_GROUPS; ++i) {
        if (!s_gk[i].used || !s_gk[i].epoch) continue;
        print_gkey(s_gk[i], nullptr);
        ng++;
    }
    Serial.printf("OK chat keys %d %d\n", np, ng);
}

static void list_groups(void)
{
    groups_load();
    String l = "OK chat groups";
    for (int i = 0; i < s_grpN; ++i) {
        char id[7];
        hex_id(s_grp[i], id);
        l += " g";
        l += id;
    }
    Serial.println(l);
}

/* chat pic... : a picture from the app, then sent */
static bool pic_console(const String &a)
{
    PicOut &p = s_po;
    if (a.startsWith("picbegin ")) {
        String r = a.substring(9);
        r.trim();
        int sp = r.indexOf(' ');
        String rest = sp > 0 ? r.substring(sp + 1) : "";
        rest.trim();
        int sp2 = rest.indexOf(' ');
        String sizeS = sp2 > 0 ? rest.substring(0, sp2) : rest, tmS = sp2 > 0 ? rest.substring(sp2 + 1) : "";
        tmS.trim();
        strict_mark(tmS);   /* (an app's "!": every picture is sealed now) */
        Conv c;
        uint8_t tm;
        long size = sizeS.toInt();
        if (sp < 0 || !who(r.substring(0, sp), c) || size < 1 || size > CHAT_PIC_MAX || !timer_arg(tmS, tm)) {
            Serial.printf("ERR chat: picbegin <all|NODEID|gGROUP> <bytes, 1 to %d> [timer 0-%d]\n", CHAT_PIC_MAX, CHAT_TIMER_MAX);
            return true;
        }
        if (p.sending) {
            Serial.println("ERR chat: a picture is still going out");
            return true;
        }
        if (!p.buf) p.buf = (uint8_t *)big(CHAT_PIC_MAX);
        if (!p.buf) {
            Serial.println("ERR chat: no memory for a picture");
            return true;
        }
        p.c = c;
        p.timer = tm;
        p.expect = (int)size;
        p.size = 0;
        p.mid = esp_random();
        p.n = (uint8_t)((size + CHAT_PIECE - 1) / CHAT_PIECE);
        p.endedAt = 0;
        Serial.printf("OK chat picbegin %lu\n", (unsigned long)p.mid);
        return true;
    }
    if (a.startsWith("picdata ")) {
        String r = a.substring(8);
        r.trim();
        int sp = r.indexOf(' ');
        long off = sp > 0 ? r.substring(0, sp).toInt() : -1;
        if (!p.buf || p.sending || !p.expect) {
            Serial.println("ERR chat: no picture begun");
            return true;
        }
        if (off != p.size) {
            Serial.printf("ERR chat: expected offset %d\n", p.size);
            return true;
        }
        String b64 = r.substring(sp + 1);
        b64.trim();
        size_t n = 0;
        if (mbedtls_base64_decode(p.buf + p.size, (size_t)(p.expect - p.size), &n, (const unsigned char *)b64.c_str(),
                                  b64.length()) != 0 || n == 0) {
            Serial.println("ERR chat: the data is not base64, or past the picture's size");
            return true;
        }
        p.size += (int)n;
        Serial.printf("OK chat picdata %d\n", p.size);
        return true;
    }
    if (a == "picsend") {
        if (!p.buf || p.sending || !p.expect || p.size != p.expect) {
            Serial.printf("ERR chat: the picture is not all here (%d of %d bytes)\n", p.size, p.expect);
            return true;
        }
        if (!talk_mesh_up()) {
            Serial.println("ERR chat: the mesh is off");
            return true;
        }
        p.sealed = false;
        p.waitKey = false;
        p.epoch = 0;
        if (p.c.k == CV_DM) {
            bool waiting = false;
            if (dm_send_key(p.c.id, p.key, &waiting)) p.sealed = true;
            else if (waiting) {   /* its post-quantum key being made: the pieces go once it is (pic_service) */
                p.sealed = true;
                p.waitKey = true;
                p.waitAt = millis();
            } else {
                Serial.println("ERR chat: no key for that node yet: asked for it");
                return true;
            }
        } else if (p.c.k == CV_GRP) {
            GKey *k = gk_find(p.c.id);
            if (k && k->epoch && (k->stale || !k->pq) && k->n) gk_rekey(*k);   /* (a new key first: its boxes go before the pieces) */
            if (!k || !k->epoch || !k->pq) {
                Serial.println("ERR chat: no key for that group yet");
                return true;
            }
            memcpy(p.key, k->key, 32);
            p.epoch = k->epoch;
            p.sealed = true;
        }
        memset(p.want, 0, CHAT_BITS);
        memset(p.next, 0, CHAT_BITS);
        for (int i = 0; i < p.n; ++i) chat_bit_set(p.want, i);
        p.cursor = 0;
        p.round = 0;
        p.pass = 0;
        p.passes = 1;
        p.lastSent = 0;
        p.roundAt = millis();
        /* the pieces straight to nodes in direct range (no relays), else carried on */
        p.ttl = s_picTtl ? s_picTtl : meshDirectRange(p.c.k == CV_DM ? p.c.id : nullptr, 60000) ? 1 : 4;
        diag("pic %lu: %u pieces, ttl %u", (unsigned long)p.mid, p.n, p.ttl);
        p.sending = true;
        p.expect = 0;   /* sent: a new picbegin for the next */
        uint8_t self[3];
        meshSelfId(self);
        Serial.printf("OK chat pic %lu %u\n", (unsigned long)p.mid, p.n);
        keep(self, p.c, p.mid, CHAT_K_PIECE, true, 0, p.timer, nullptr, p.size, p.n, false, p.sealed);
        return true;
    }
    if (a.startsWith("picgap ")) {
        int g = a.substring(7).toInt();
        if (g >= 10 && g <= 500) s_picGap = (uint16_t)g;
        Serial.printf("OK chat picgap %u\n", s_picGap);
        return true;
    }
    if (a.startsWith("picttl ")) {
        int t = a.substring(7).toInt();
        if (t >= 0 && t <= 4) s_picTtl = (uint8_t)t;
        Serial.printf("OK chat picttl %u\n", s_picTtl);
        return true;
    }
    if (a.startsWith("picget ")) {
        String r = a.substring(7);
        r.trim();
        int sp = r.indexOf(' ');
        uint8_t from[3];
        uint32_t mid = sp > 0 ? (uint32_t)strtoul(r.substring(sp + 1).c_str(), nullptr, 10) : 0;
        if (sp < 0 || !hex3(r.substring(0, sp), from)) {
            Serial.println("ERR chat: picget <NODEID> <mid>");
            return true;
        }
        for (auto &s : s_pi) {
            if (!s.used || !s.done || s.r.mid != mid || memcmp(s.r.from, from, 3) != 0) continue;
            s.outOff = 0;
            s.old = true;
            s.stallAt = millis();
            Serial.printf("OK chat picget %lu\n", (unsigned long)mid);
            return true;
        }
        Serial.println("ERR chat: that picture is no longer here");
        return true;
    }
    return false;
}

/* A text or an info (kind) from the app: built, sent (its copies), kept. */
static void send_msg(const Conv &c, uint8_t kind, uint8_t timer, const uint8_t *bytes, int n)
{
    if (!talk_mesh_up()) {
        Serial.println("ERR chat: the mesh is off");
        return;
    }
    if (out_free_n() < (c.k == CV_GRP && kind == CHAT_K_INFO ? 2 : 1)) {   /* (a group's info may go under two keys) */
        Serial.println("ERR chat: busy, a moment");
        return;
    }
    chat_msg_t m = {};
    conv_head(c, m);
    m.kind = kind;
    m.timer = timer;
    m.mid = esp_random();
    m.text = (const char *)bytes;
    m.textLen = n;
    uint8_t self[3];
    meshSelfId(self);
    /* a group's info from the app: a new key when its members change (members_update), and the
     * info under the key before too when someone was taken out; leaving, the info goes under the
     * key there is and this board's goes (one from before post-quantum keys, or none: nothing goes,
     * this board leaves on its own) */
    uint8_t old[32];
    uint16_t oldEpoch = 0;
    bool leaving = false;
    GKey *gk = nullptr;
    if (c.k == CV_GRP && kind == CHAT_K_INFO) {
        chat_info_t i;
        chat_info_parse(bytes, n, &i);   /* (the console checked it) */
        leaving = !chat_info_has(&i, self);
        if (!leaving && !(gk = members_update(c.id, i, old, &oldEpoch))) {
            Serial.println("ERR chat: no memory for the group's key");
            return;
        }
    }
    uint8_t body[CHAT_BODY_MAX];
    bool sealed = false, waiting = false, alone = false;
    int len = 0;
    if (leaving) {
        /* under the key there is, stale or not: a board that leaves never makes the next one */
        GKey *k = gk_find(c.id);
        if (k && k->epoch && k->pq) {
            len = chat_build_sealed(&m, k->key, k->epoch, self, body, sizeof body);
            sealed = len > 0;
        }
        alone = !len;
    } else {
        len = seal_for(c, m, body, sizeof body, &sealed, &waiting);
    }
    /* a DM whose post-quantum key is being made: kept, and sent once it is (text_retry_service) */
    if (!len && waiting) sealed = true;
    if (!len && !waiting && !alone && c.k == CV_DM) {
        key_need(c.id);
        Serial.println("ERR chat: no key for that node yet: asked for it");
        return;
    }
    if (!len && !alone && c.k == CV_GRP) {
        Serial.println("ERR chat: no key for that group yet");
        return;
    }
    if (!len && !waiting && !alone) {
        Serial.println("ERR chat: it does not fit");
        return;
    }
    /* a group's info after its boxes (one every BOX_GAP_MS; one waiting for its member's
     * post-quantum key holds it, INFO_HOLD_MS at most): its members can open it as it comes */
    int boxes = gk ? boxes_queued(c.id) : 0;
    uint16_t d = gk ? (uint16_t)(boxes * (BOX_GAP_MS + 20) + 150) : 0;
    ChatOut *o = len ? out_text(body, len, d, m.mid) : nullptr;
    if (o && boxes) {
        memcpy(o->boxG, c.id, 3);
        o->boxWait = true;
    }
    if (oldEpoch) {   /* the boards taken out read, under the key they have, that they were (all its copies:
                       * the members' receipts are not theirs) */
        int l2 = chat_build_sealed(&m, old, oldEpoch, self, body, sizeof body);
        if (l2) out_text(body, l2, 150, 0);
        memset(old, 0, sizeof old);
    }
    if (len) meshHoldRadio(d + TEXT_SPAN + 2500);   /* on the channel for its copies and the receipts */
    chat_seen_first(sealed ? &s_seenSealed : &s_seenOpen, self, m.mid, chat_conv_tag(&m));   /* our own coming back is not new */
    if (gk && !oldEpoch) print_gkey(*gk, self); /* the key it went under, new or not (the app's may be behind) */
    Serial.printf("OK chat %lu\n", (unsigned long)m.mid);
    ChatKept *k;
    if (kind == CHAT_K_INFO) {
        info_in(self, m, c, true, sealed, OPEN_NONE);   /* this board in the group, or out of it, as it says */
        if (leaving) gk_forget(c.id);           /* (after its info went: sealed under it) */
        k = kept_mine(m.mid);
    } else {
        k = keep(self, c, m.mid, CHAT_K_TEXT, true, 0, timer, (const char *)bytes, n, 0, false, sealed);
    }
    if (k) {
        k->sentAt = millis();
        k->wait = waiting ? 1 : 0;
        if (alone) k->tries = TEXT_RETRIES;   /* (nothing went: nothing to send again) */
    }
    if (waiting) diag("msg %lu: waits for its post-quantum key", (unsigned long)m.mid);
    if (alone) diag("g%02X%02X%02X: left on this board alone (no post-quantum key for it: nothing sent)", c.id[0], c.id[1], c.id[2]);
    out_service(millis());                       /* the first copy at once */
}

bool chat_console(const String &verb, const String &rest)
{
    if (verb != "chat") return false;
    String a = rest;
    a.trim();
    if (a.length() == 0 || a == "list") {
        list_all();
        return true;
    }
    if (a == "groups") {
        list_groups();
        return true;
    }
    if (a == "keys") {
        list_keys();
        return true;
    }
    if (a.startsWith("trust ") || a.startsWith("ask ")) {
        bool trust = a.startsWith("trust ");
        String r = a.substring(trust ? 6 : 4);
        r.trim();
        String fpS;
        int sp = r.indexOf(' ');
        if (sp > 0) {
            fpS = r.substring(sp + 1);
            fpS.trim();
            r = r.substring(0, sp);
        }
        uint8_t id[3], fp[8];
        bool fpOk = fpS.length() == 16;
        for (int j = 0; fpOk && j < 8; ++j) {
            char two[3] = { fpS[2 * j], fpS[2 * j + 1], 0 }, *end = nullptr;
            fp[j] = (uint8_t)strtol(two, &end, 16);
            fpOk = *end == 0;
        }
        if (!hex3(r, id) || (trust && !fpOk)) {
            Serial.println("ERR chat: trust <NODEID> <its new key's fingerprint, 16 hex> | ask <NODEID>");
            return true;
        }
        keys_load();
        if (!trust) {
            if (s_peers && chat_peer_find(s_peers, id)) print_peer(id, "ok");   /* here already: said (the app's may be behind) */
            else key_frame(id, true);   /* (the app asks: no wait) */
            Serial.printf("OK chat ask %s\n", r.c_str());
            return true;
        }
        if (!s_peers || !chat_peer_find(s_peers, id) || !chat_peer_find(s_peers, id)->changed) {
            Serial.println("ERR chat: no changed key for that node");
            return true;
        }
        if (!chat_peer_trust(s_peers, id, fp)) {
            Serial.println("ERR chat: that is not the key heard for that node: compare its safety code again");
            print_peer(id, "ok");
            return true;
        }
        dk_forget(id);
        if (s_pq) chat_pq_forget(s_pq, id);   /* (its post-quantum keys stood on the key before: made again) */
        chat_peer_find(s_peers, id)->pq = false;   /* (a board with a new key may run other firmware: asked again) */
        keys_dirty();
        print_peer(id, "ok");
        boxes_for(id, true);   /* its groups' keys, to the key now trusted */
        s_pendKick = true;
        Serial.printf("OK chat trust %s\n", r.c_str());
        return true;
    }
    if (a == "selftest") {   /* the published vectors against this board's own crypto */
        int bad = chat_crypto_selftest([](const char *what, bool ok) { Serial.printf("CHATTEST %s %s\n", ok ? "ok" : "FAIL", what); });
        /* ML-KEM-768: a fixed vector OpenSSL made (keys, a ciphertext, its secret, a broken one's) */
        mlkem768_work_t *w = (mlkem768_work_t *)big(sizeof(mlkem768_work_t));
        uint8_t *scratch = (uint8_t *)big(MLKEM768_SELFTEST_SCRATCH);
        uint32_t t0 = micros();
        int kb = w && scratch ? mlkem768_selftest(w, scratch) : -1;
        Serial.printf("CHATTEST %s ML-KEM-768 (FIPS 203), %lu us\n", kb == 0 ? "ok" : "FAIL", (unsigned long)(micros() - t0));
        free(w);
        free(scratch);
        bad += kb != 0;
        Serial.printf("OK chat selftest %s\n", bad ? "FAILED" : "passed");
        return true;
    }
    if (a == "pq" || a.startsWith("pq ")) {   /* the DMs' post-quantum keys: each board's, the exchanges' counts */
        keys_load();
        String r = a.substring(2);
        r.trim();
        uint8_t id[3];
        if (r.startsWith("forget ")) {   /* a board known to have ML-KEM that no longer has (older firmware put back) */
            if (!hex3(r.substring(7), id) || !s_peers || !chat_peer_find(s_peers, id)) {
                Serial.println("ERR chat: pq forget <NODEID of a board whose key is here>");
                return true;
            }
            if (s_pq) chat_pq_forget(s_pq, id);
            chat_peer_find(s_peers, id)->pq = false;
            keys_dirty();
            print_peer(id, "ok");
            Serial.printf("OK chat pq forget %02X%02X%02X\n", id[0], id[1], id[2]);
            return true;
        }
        if (!s_pq) {
            Serial.println("ERR chat: no memory for post-quantum keys (no DMs on this board)");
            return true;
        }
        uint32_t now = millis();
        for (int i = 0; s_peers && i < CHAT_PEERS; ++i) {
            const chat_peer_t &p = s_peers->p[i];
            if (!p.used) continue;
            const chat_pq_peer_t *q = nullptr;
            for (int j = 0; j < CHAT_PQ_PEERS && !q; ++j)
                if (s_pq->peers[j].used && memcmp(s_pq->peers[j].id, p.id, 3) == 0) q = &s_pq->peers[j];
            /* "kh" 1 its KEY said its identity key's hash (0 not yet; "old" 1 firmware from before), "idk" 1
             * its identity key here (checked against that hash) */
            Serial.printf("CHATPQ {\"id\":\"%02X%02X%02X\",\"pq\":\"%s\",\"mlkem\":%d,\"kh\":%d,\"idk\":%d%s,\"age\":%ld,\"uses\":%u,\"fails\":%u}\n",
                          p.id[0], p.id[1], p.id[2], chat_pq_state_name(chat_pq_state(s_pq, p.id, now)), p.pq ? 1 : 0, p.hasKh ? 1 : 0,
                          chat_pq_has_identity(s_pq, p.id) ? 1 : 0, p.saidOld ? ",\"old\":1" : "",
                          q && q->hasCur ? (long)(ms_since(now, q->curAt, 600000u) / 1000) : -1L, q ? q->uses : 0,
                          q ? q->fails : 0);
        }
        /* (frames out and in; HAVEs: this board's, saying which pieces it has of what comes; "again": the
         * missing pieces sent again on the others') */
        Serial.printf("OK chat pq %lu made, %lu answered, %lu given up, %lu frames out, %lu in (%lu HAVEs, %lu again), %lu identity keys in, "
                      "%lu refused%s\n",
                      (unsigned long)s_pq->made, (unsigned long)s_pq->answered, (unsigned long)s_pq->failed, (unsigned long)s_pq->sent,
                      (unsigned long)s_pq->got, (unsigned long)s_pq->haves, (unsigned long)s_pq->again, (unsigned long)s_pq->idsIn,
                      (unsigned long)s_pq->idsBad, chat_pq_identity_hash(s_pq) ? "" : ", NO identity of its own yet");
        return true;
    }
    if (a.startsWith("join ") || a.startsWith("leave ")) {
        bool join = a.startsWith("join ");
        Conv c;
        String g = a.substring(join ? 5 : 6);
        g.trim();
        if (!who(g, c) || c.k != CV_GRP) {
            Serial.println("ERR chat: join|leave g<the group's six-digit id>");
            return true;
        }
        if (join) group_join(c.id);
        else {
            group_leave(c.id);
            gk_forget(c.id);   /* (its key with it: a box after this is an invitation again) */
        }
        list_groups();
        return true;
    }
    if (a.startsWith("pic") && pic_console(a)) return true;
    bool info = a.startsWith("info ");
    if (info) a = a.substring(5);
    /* <to> <base64> [timer] */
    int sp = a.indexOf(' ');
    if (sp < 0) {
        Serial.println("ERR usage: chat <all|NODEID|gGROUP> <base64 of the text> [timer 0-5] [!] | chat info <to> <base64> [!] | chat list | "
                       "chat groups | chat keys | chat trust|ask NODEID | chat join|leave gGROUP | chat picbegin|picdata|picsend|picget | "
                       "chat selftest | chat pq [forget NODEID]");
        return true;
    }
    String to = a.substring(0, sp), b64 = a.substring(sp + 1);
    b64.trim();
    String tmS;
    int sp2 = b64.indexOf(' ');
    if (sp2 > 0) {
        tmS = b64.substring(sp2 + 1);
        tmS.trim();
        b64 = b64.substring(0, sp2);
    }
    strict_mark(tmS);   /* (an app's "!": every DM and group message is sealed now) */
    Conv c;
    uint8_t tm;
    if (!who(to, c)) {
        Serial.println("ERR chat: to all, to a node's six-digit id or to g and a group's");
        return true;
    }
    if (!timer_arg(tmS, tm)) {
        Serial.printf("ERR chat: a timer is 0 to %d\n", CHAT_TIMER_MAX);
        return true;
    }
    static uint8_t bytes[CHAT_TEXT_MAX + 4];
    size_t n = 0;
    if (mbedtls_base64_decode(bytes, sizeof bytes, &n, (const unsigned char *)b64.c_str(), b64.length()) != 0 || n == 0 ||
        n > CHAT_TEXT_MAX) {
        Serial.printf("ERR chat: the text is empty, over %d bytes, or not base64\n", CHAT_TEXT_MAX);
        return true;
    }
    if (info) {
        chat_info_t i;
        if (!chat_info_parse(bytes, (int)n, &i)) {
            Serial.println("ERR chat: that is not a conversation's info");
            return true;
        }
        send_msg(c, CHAT_K_INFO, 0, bytes, (int)n);
        return true;
    }
    if (!chat_utf8_ok((const char *)bytes, (int)n)) {
        Serial.println("ERR chat: the text is not UTF-8");
        return true;
    }
    if (c.k == CV_GRP && !in_group(c.id)) {
        Serial.println("ERR chat: this board is not in that group");
        return true;
    }
    send_msg(c, CHAT_K_TEXT, tm, bytes, (int)n);
    return true;
}

// Only fleet-wide text may appear on the opt-in transparent screen. Never
// carry private conversations, disappearing messages or delivery failures.
bool glass_fleet_text(char *from,char *text,size_t size,uint32_t &at)
{
    for (int i=0;s_kept && i<s_keptN;++i) {
        const ChatKept &k=s_kept[(s_keptNext+CHAT_KEEP-1-i)%CHAT_KEEP];
        if (k.c.k!=CV_ALL || k.kind!=CHAT_K_TEXT || k.gone || k.failed || k.wait || k.timer || !k.len) continue;
        if (k.mine) strcpy(from,"ME");
        else hex_id(k.from,from);
        size_t n=k.len<size-1 ? k.len : size-1;
        memcpy(text,k.text,n);
        text[n]=0;
        at=k.at;
        return true;
    }
    return false;
}
