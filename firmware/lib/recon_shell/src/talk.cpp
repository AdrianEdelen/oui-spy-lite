/**
 * talk.cpp - TALK, push to talk (talk.h). Three contexts, each its own part:
 *
 *   the microphone's task  talk_mic_tap: every read through the TX chain; while an over is on, cut into
 *                          40 ms frames, into the TX ring (8 frames): 16 kHz, for the encoder's task
 *                          (talk_opus.h) to pack as Opus, or packed here as ADPCM (`talk codec adpcm`, or
 *                          no memory for the encoder); while an app asks for this board's microphone and
 *                          no over is on, ADPCM frames for the app's ears
 *   the shell's loop       talk_service: the presses to the floor, the TX ring to the air (sealed on
 *                          the S3 and sent by the C5, or by this board's own radio on the mesh's
 *                          channel), the C5 kept on TALK's channel, the chirps; meshOnVoice (mesh.cpp's
 *                          drain, the same loop): a frame heard, by either radio, to the floor, the
 *                          signal bar, the app, and the Recon's own beeper when no app plays it
 *                          (piezo_voice.h); shell_link_talk: what the C5 says
 *   the apps               console lines (talk_console) and LINK_T_VOICE packets (app_send)
 * The TX ring has one writer (the microphone's task) and one reader (the loop); the encoder has a
 * frame of it in between, by its state (SLOT_*). Everything else is the loop's.
 */
#include "talk.h"

#include "talk_core.h"
#include "chat.h"
#include "chat_core.h"   /* a conversation's voice sealed (chat_voice_seal) */

#include <Arduino.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <string.h>

#include "link_proto.h"
#include "mesh.h"
#include "piezo_voice.h"  /* what is heard, out of the Recon's own beeper */
#include "talk_opus.h"    /* this Recon's own voice as Opus */
#include "rb_ble.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "shell.h"
#include "skey_link.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "ms_time.h"
#ifndef BOARD_OUISPY_XIAO
#include "mic.h"
#define TALK_HAS_MIC 1
#define TALK_HAS_C5  1
#else
#define TALK_HAS_MIC 0
#define TALK_HAS_C5  0
#endif

#include "rb_out_redirect.h"   /* last: the `talk` lines reach the phone over Bluetooth too */

uint32_t g_talk_draw_us, g_talk_push_us, g_talk_gap_ms;

/* ------------------------------------------------------------ state */
#define RING      8                           /* frames between the microphone and the loop: 320 ms */
#define ECHO_MAX  250                         /* an ECHO over kept: 10 s */
#define STALE_MS  300                         /* a frame no radio could take for this long: dropped */
#define SLOW_MS   240                         /* a frame the encoder has not packed for this long: packed here (the
                                               * ring is full at 320) */
#define SLOW_OVERS 2                          /* so many overs like that, one after another: ADPCM from then on, */
#define SLOW_REST (5 * 60 * 1000)             /* ms: for so long. Then it has another try */
#define RF_SLOTS  64                          /* the signal bar's history: 6.4 s */
#define TALK_NVS  "recon-talk"

enum { DEST_AIR = 0, DEST_APP = 1 };          /* a microphone frame: an over's, or the app's to hear */
typedef struct {
    uint8_t len;
    bool end;
    uint8_t dest;
    uint8_t sess, conv;                       /* its over, and whose that is (s_conv) */
    uint16_t seq;
    uint32_t ms;                              /* when its last sample came in */
    uint8_t body[TALK_BODY_MAX];
} txslot_t;
/* How far a frame in the ring is. The loop takes it once it is READY; an Opus one is the encoder's till then, or, if
 * that cannot, the loop's own to pack. */
enum { SLOT_READY = 0, SLOT_PCM, SLOT_TAKEN, SLOT_WRITES, SLOT_HERE };

/* An over in a direct message or a group (talk_core.h version 2): sealed under that conversation's
 * own key (chat.cpp chat_voice_tx), heard only by its boards. ck 0: the fleet's, as before. */
typedef struct {
    uint8_t ck, to[3];
    uint8_t vk[32];
    uint16_t epoch;
    bool nokey;                               /* its key went between the press and the over: nothing of it goes */
} conv_t;

static bool s_ready;
static talk_floor_t s_floor;                  /* the loop's */
static uint8_t s_self[3];
static volatile int s_ptt;                    /* TALK_BY_* bits held */
void coscan_batt_quiet(void) __attribute__((weak));   /* c5_coscan.cpp: the battery meter told of a load */
static bool s_screen, s_chirp = true, s_voice = true, s_echo, s_log;
static uint8_t s_freq;                        /* 0 the mesh's channel, else 1-11 */

/* TX: the loop says, the microphone's task does */
static volatile bool s_txOn;                  /* an over is wanted (loop) */
static volatile uint8_t s_txSess;
static volatile bool s_txActive;              /* the microphone's task is cutting frames (its own) */
static talk_tx_t *s_tx;                       /* the TX chain, the microphone's task's */
static talk_adpcm_t s_enc;
static int16_t *s_cur;                        /* the frame being filled, TALK_FRAME_N or TALK_WIDE_N */
static int s_curN;
static uint16_t s_txSeqW;
static uint8_t s_txSessW, s_txCodecW = TALK_CODEC_ADPCM, s_txConvW;
static txslot_t *s_ring;
static uint8_t s_slot[RING];                  /* SLOT_*, each frame's (here: what two cores settle between them has to
                                               * be in internal RAM) */
static int16_t *s_tapOut;                     /* the microphone's task's: a read through the TX chain */
static uint8_t *s_tapData;                    /* its ADPCM frame being packed */
static volatile uint32_t s_rHead, s_rTail;    /* frames written (the task), taken (the loop) */
static volatile float s_txLevel;
static volatile uint32_t s_txDropFull;
static volatile uint8_t s_txCodec = TALK_CODEC_ADPCM;   /* the over's (the loop says, before s_txOn) */
static volatile uint8_t s_txConvI;            /* ... and whose it is: s_conv[] */
#if TALK_OPUS_TX
static bool s_opus = true;                    /* `talk codec opus|adpcm`, kept */
static uint8_t s_slow;                        /* overs in a row the encoder could not keep up with, */
static uint32_t s_slowMs;                     /* and when the last one was */
static uint32_t s_asAdpcm;                    /* overs that went as ADPCM though Opus was wanted */
static volatile bool s_nextWide;              /* the next over will be Opus (the loop's; for the chain that runs till then) */
static talk_wide_t *s_wide;                   /* its TX chain, the microphone's task's */
static volatile bool s_wideOn;                /* that one ran last, not s_tx (the same task's) */
static int16_t *s_pcm;                        /* what waits to be packed: TALK_WIDE_N for each frame of the ring */
static uint32_t s_packW;                      /* the encoder's: the frame of the ring it is at, */
static int s_packSess;                        /* and the over it is in (-1 none yet) */
/* an over that goes on without the encoder: the loop packs the rest of it */
static volatile int s_here = -1;              /* the last one like that (the loop's; the encoder leaves it be) */
static struct here_t {
    uint8_t sess;                             /* the over it goes on as */
    talk_half_t half;
    talk_adpcm_t enc;
    float x[64];
    int16_t v[TALK_FRAME_N];
    uint8_t data[TALK_FRAME_N / 2];
} *s_hereP;
#endif

/* the app (the phone's or the Mac's, over Bluetooth or USB) */
static uint32_t s_appUntil;                   /* `talk app <s>`: voice streams to the app until then (0 off) */
static bool s_appMic;                         /* and this device's own microphone with it */
static bool s_appQuiet;                       /* it shows the voice and does not play it (`talk app <s> quiet`) */
static volatile bool s_monOn;                 /* the loop's: the microphone streams to the app (no over on) */
static bool s_monActive;                      /* the microphone's task's */
static uint8_t s_monSessW;
static uint16_t s_monSeqW;
static bool s_appOver;                        /* the over on the air is the app's (its microphone) */
static bool s_appEnded;                       /* its END went with its last frame */
static uint16_t s_appSeq;
static uint32_t s_appUpMs;                    /* its last frame in */
static uint32_t s_appSent, s_appDrop, s_upSent, s_upFull, s_upBad, s_upIdle;
static char s_stShown[200];                   /* the last TALKST said */

/* What seals TALK's frames, for the apps to show: the mesh's AES-256-GCM (its key a SHA-256 of
 * the fleet key, mesh.cpp encSetup), or none with no fleet key set (the frames go in the clear). */
static const char *cipher_name(void) { return talk_sealed() ? "AES-256-GCM" : "none"; }

/* the C5 (the Recon's TALK radio) */
static link_talk_state_t s_c5;                /* its last STATE */
static uint32_t s_c5Ms;                       /* when it came (0 never) */
static uint32_t s_c5OnAt;                     /* the last ON sent */
static uint8_t s_c5Ch;                        /* the channel it was asked for */
static bool s_c5Want;
#if TALK_HAS_C5
static uint32_t s_c5HeardAt;                  /* another's over last heard here (0 never) */
#define TALK_C5_HEARD_MS 4000                 /* the C5 stays on TALK's channel this long after: the reply */
#endif
static uint32_t s_c5Sent, s_c5Rx, s_c5Full;
/* the frames handed to the C5, to time each one this board's own radio hears back (meshOnVoiceSelf):
 * the S3 to the C5, the C5 to the air, the air back into the S3, measured */
static struct { uint8_t sess; uint16_t seq; uint32_t us; } s_txLog[32];
static int s_txLogI;
static uint32_t s_selfN, s_selfSum, s_selfMin, s_selfMax, s_selfOther;

static uint8_t s_pressCk, s_pressTo[3];       /* the press's (`talk ptt|pttapp on <to>`), taken by the over it starts */
static conv_t s_conv[4];                      /* the last overs' (s_txConvI the newest): the last frames of one are still
                                               * being packed as quick presses start the next */
static char s_rxConv[8], s_txConv[8];         /* who it is with, for the apps: a node's id, g and a group's, or "" */
static uint32_t s_rx2Other, s_tx2Drop;        /* conversations' frames not this board's (or not opened); ours that did not seal */

/* heard */
static bool s_rxOn;                           /* an over is coming in (for its chirps) */
static uint8_t s_rxId[3], s_rxSess;
static uint8_t s_rxVoice;                     /* its number for this board's beeper (piezo_voice_next) */
static talk_seen_t s_seen;                    /* the over's numbers: copies and late frames */
static uint32_t s_rxDup;
static uint32_t s_overMs;                     /* when this over began (TX or RX) */
static uint32_t s_endedMs;                    /* when the last over heard ended */
static uint8_t s_lastId[3];
static bool s_haveLast;
static int8_t s_rssi;
static uint32_t s_rssiMs;
static int8_t s_rf[RF_SLOTS];
static uint8_t s_rfSent[RF_SLOTS];
static uint32_t s_rfSlot;

/* counters */
static uint32_t s_txOvers, s_txSent, s_txStale, s_txNoRadio, s_yields, s_capSum, s_capN, s_capMax;
static uint32_t s_rxOvers, s_rxFrames, s_rxBad, s_rxIgn, s_rxOther, s_rxTest, s_rxLost;

/* the END sent again, alone, a moment after the over's last frame */
static uint32_t s_endAgainAt;
static uint8_t s_endSess, s_endCodec, s_endConv;
static uint16_t s_endSeq;

/* ECHO: an over kept, then handed to the app as if heard */
static uint8_t (*s_echoBody)[TALK_BODY_MAX];
static uint8_t *s_echoLen;
static int s_echoN, s_echoPlay;
static uint32_t s_echoAt;

/* `talk air`: test frames of a sealed size, 25 a second, on this board's own radio */
static int s_airLeft, s_airBody;
static uint32_t s_airAt;
static uint16_t s_airSeq;

/* the chirps: notes for the buzzer, one after another (shell_beep) */
typedef struct { uint16_t hz, ms; } note_t2;
static note_t2 s_notes[8];
static volatile int s_noteN;                  /* 0: none on (talk_toning, from the voice's task) */
static int s_noteI;
static uint32_t s_noteAt;
static int s_later = -1;                      /* a chirp that waits for the voice being said (TONE_*; -1 none) */
static uint32_t s_laterMs;

static void *ps(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static void hex_id(const uint8_t id[3], char out[7]) { snprintf(out, 7, "%02X%02X%02X", id[0], id[1], id[2]); }

#if TALK_HAS_MIC
static void talk_mic_tap(const int16_t *pcm, int n, uint32_t rate);
#endif

static bool ensure(void)
{
    if (s_ready) return true;
    static bool failed;
    if (failed) return false;
    s_tx = (talk_tx_t *)ps(sizeof(talk_tx_t));
    s_cur = (int16_t *)ps(TALK_WIDE_N * sizeof(int16_t));
    s_ring = (txslot_t *)ps(RING * sizeof(txslot_t));
    /* PSRAM, these too: internal RAM is the radios' */
    s_tapOut = (int16_t *)ps((1024 / 2 + TALK_WIDE_BLK) * sizeof(int16_t));
    s_tapData = (uint8_t *)ps(TALK_FRAME_N / 2);
    if (!s_tx || !s_cur || !s_ring || !s_tapOut || !s_tapData) {
        failed = true;
        return false;
    }
#if TALK_OPUS_TX
    s_wide = (talk_wide_t *)ps(sizeof(talk_wide_t));
    s_pcm = (int16_t *)ps(RING * TALK_WIDE_N * sizeof(int16_t));
    s_hereP = (here_t *)ps(sizeof(here_t));
    if (!s_wide || !s_pcm || !s_hereP) {
        failed = true;
        return false;
    }
    talk_wide_init(s_wide);
#endif
    talk_tx_init(s_tx);
    talk_adpcm_init(&s_enc);
    meshSelfId(s_self);
    talk_floor_init(&s_floor, s_self, (uint8_t)esp_random());
    for (int i = 0; i < RF_SLOTS; ++i) s_rf[i] = -128;
    s_rfSlot = millis() / TALK_RF_SLOT_MS;
    Preferences p;
    if (p.begin(TALK_NVS, true)) {
        s_freq = p.getUChar("freq", 0);
        s_chirp = p.getBool("chirp", true);
        s_voice = p.getBool("voice", true);
#if TALK_OPUS_TX
        s_opus = p.getBool("opus", true);
#endif
        p.end();
    }
    if (s_freq > 11 || (!TALK_HAS_C5 && s_freq)) s_freq = 0;
#if TALK_HAS_MIC
    mic_set_tap(talk_mic_tap);
#endif
    s_ready = true;
    return true;
}

static void save(void)
{
    Preferences p;
    if (!p.begin(TALK_NVS, false)) return;
    p.putUChar("freq", s_freq);
    p.putBool("chirp", s_chirp);
    if (PIEZO_VOICE) p.putBool("voice", s_voice);
#if TALK_OPUS_TX
    p.putBool("opus", s_opus);
#endif
    p.end();
}

static void ev(const char *what, const char *extra = "")
{
    if (s_log) Serial.printf("TALKEV {\"ev\":\"%s\",\"ms\":%lu%s}\n", what, (unsigned long)millis(), extra);
}

/* ------------------------------------------------------------ the signal bar */
static void rf_advance(uint32_t slot)
{
    if (slot - s_rfSlot > RF_SLOTS) {         /* long quiet: all of it is old */
        for (int i = 0; i < RF_SLOTS; ++i) {
            s_rf[i] = -128;
            s_rfSent[i] = 0;
        }
        s_rfSlot = slot;
        return;
    }
    while (s_rfSlot != slot) {
        s_rfSlot++;
        s_rf[s_rfSlot % RF_SLOTS] = -128;
        s_rfSent[s_rfSlot % RF_SLOTS] = 0;
    }
}

/* A frame heard at rssi (0: unknown, drawn mid-scale), or one sent (sent). */
static void rf_note(int8_t rssi, bool sent)
{
    rf_advance(millis() / TALK_RF_SLOT_MS);
    int i = s_rfSlot % RF_SLOTS;
    if (sent) {
        s_rfSent[i] = 1;
        return;
    }
    int8_t v = rssi ? rssi : -70;
    if (v > s_rf[i]) s_rf[i] = v;
}

int talk_rf(int8_t *rssi, uint8_t *sent, int n)
{
    if (!s_ready) return 0;
    rf_advance(millis() / TALK_RF_SLOT_MS);
    if (n > RF_SLOTS) n = RF_SLOTS;
    for (int k = 0; k < n; ++k) {
        int i = (s_rfSlot - k) % RF_SLOTS;
        rssi[k] = s_rf[i];
        sent[k] = s_rfSent[i];
    }
    return n;
}

/* ------------------------------------------------------------ the chirps */
enum { TONE_IN, TONE_ROGER, TONE_LOST, TONE_BUSY, TONE_CHAT };

static void tone(int which)
{
    if (!s_chirp || !rbmesh_buzzer_on()) return;
    /* On the Recon (rb_buzz.h RB_PIEZO_HZ) each up an octave or two, by the piezo's 4 kHz where it is
     * loudest, every chirp still higher or lower than the others as it was; the OUI SPY's as they were. */
    static const note_t2 k_in[] = { { RB_NOTICE(3200, 1600), 40 }, { 0, 25 }, { RB_NOTICE(4400, 2200), 60 } };    /* rising: someone talks */
    static const note_t2 k_roger[] = { { RB_NOTICE(4000, 2000), 45 }, { 0, 15 }, { RB_NOTICE(3000, 1500), 75 } }; /* falling: over */
    static const note_t2 k_lost[] = { { RB_NOTICE(2400, 600), 90 } };                                         /* low: it just stopped */
    static const note_t2 k_busy[] = { { RB_NOTICE(2000, 500), 110 }, { 0, 40 }, { RB_NOTICE(2000, 500), 110 } };  /* refused */
    static const note_t2 k_chat[] = { { RB_NOTICE(5200, 2600), 30 }, { 0, 45 }, { RB_NOTICE(5200, 2600), 30 } };  /* two quick blips: a message */
    const note_t2 *t = which == TONE_IN ? k_in : which == TONE_ROGER ? k_roger : which == TONE_LOST ? k_lost : which == TONE_CHAT ? k_chat : k_busy;
    int n = which == TONE_IN ? 3 : which == TONE_ROGER ? 3 : which == TONE_LOST ? 1 : 3;
    memcpy(s_notes, t, n * sizeof(note_t2));
    s_noteI = 0;
    s_noteAt = millis();
    s_noteN = n;
}

bool talk_toning(void) { return s_noteN != 0; }

/* The chirp of an over that comes in, or is done: at once, or as soon as the beeper has said the voice it is at:
 * the rest of the over before the one that comes in, all of the one that is done. */
static void tone_after(int which, uint32_t now)
{
    s_later = -1;
    if (!piezo_voice_busy()) {
        tone(which);
        return;
    }
    s_later = which;
    s_laterMs = now;
}

static void tone_tick(uint32_t now)
{
    if (s_later >= 0) {
        const int said = piezo_voice_over();
        const bool go = s_later == TONE_IN ? said < 0 || said == s_rxVoice : !piezo_voice_busy();
        if (go || now - s_laterMs > 4000) {
            tone(s_later);
            s_later = -1;
        }
    }
    if (!s_noteN || (int32_t)(now - s_noteAt) < 0) return;
    if (s_noteI >= s_noteN) {                 /* the last one is over */
        s_noteN = 0;
        return;
    }
    const note_t2 &t = s_notes[s_noteI++];
    if (t.hz) shell_beep(t.hz, t.ms);
    s_noteAt = now + t.ms;
}

/* ------------------------------------------------------------ the microphone's task */
#if TALK_HAS_MIC
/* What is in the frame goes into the ring: a frame's body, or (Opus) its samples, for the encoder to make that of. */
static void emit(bool end, uint8_t dest)
{
    const bool air = dest == DEST_AIR, opus = air && s_txCodecW == TALK_CODEC_OPUS;
    int n = s_curN & ~1;
    talk_frame_t f = {};
    f.codec = opus ? TALK_CODEC_OPUS : TALK_CODEC_ADPCM;
    f.sess = air ? s_txSessW : s_monSessW;
    f.seq = air ? s_txSeqW : s_monSeqW;
    f.flags = end ? TALK_F_END : 0;
    if (!opus) {
        f.st = s_enc;
        talk_adpcm_encode(&s_enc, s_cur, n, s_tapData);
        f.data = s_tapData;
        f.ndata = n / 2;
    }
    uint32_t h = s_rHead;
    if (h - s_rTail >= RING) {
        s_txDropFull++;                       /* the loop has not taken the last 320 ms: this one goes */
    } else {
        txslot_t *s = &s_ring[h % RING];
        uint8_t is = SLOT_READY;
        s->len = 0;
#if TALK_OPUS_TX
        if (opus) {
            int16_t *pcm = s_pcm + (h % RING) * TALK_WIDE_N;
            memcpy(pcm, s_cur, (size_t)n * sizeof *pcm);
            memset(pcm + n, 0, (size_t)(TALK_WIDE_N - n) * sizeof *pcm);   /* (the last one of an over, filled up with silence) */
            is = SLOT_PCM;
        }
#endif
        if (is == SLOT_READY) s->len = (uint8_t)talk_frame_build(&f, s->body, sizeof s->body);
        s->end = end;
        s->dest = dest;
        s->sess = f.sess;
        s->conv = s_txConvW;
        s->seq = f.seq;
        s->ms = millis();
        __atomic_store_n(&s_slot[h % RING], is, __ATOMIC_RELEASE);
        __sync_synchronize();                 /* the slot is down before the head says so */
        s_rHead = h + 1;
    }
    if (dest == DEST_AIR) s_txSeqW++;
    else s_monSeqW++;
    s_curN = 0;
}

/* A read through the TX chain of 16 kHz (Opus) or of 8; how many samples came of it. */
static int chain(bool wide, const int16_t *pcm, int n, int16_t *v)
{
#if TALK_OPUS_TX
    s_wideOn = wide;
    if (wide) {
        const int m = talk_wide_run(s_wide, pcm, n, v);
        s_txLevel = s_wide->peak * s_wide->gain;
        return m;
    }
#else
    (void)wide;
#endif
    int m = talk_tx_run(s_tx, pcm, n, v);
    s_txLevel = s_tx->peak * s_tx->gain;
    return m;
}

/* Every read of the microphone (32 kHz, its task): the TX chain always runs while TALK wants the
 * microphone (the level and the gate stay warm); an over's frames are cut from it. The read in which
 * a press began, and the one in which it ended, are left out: the button's click. */
static void talk_mic_tap(const int16_t *pcm, int n, uint32_t rate)
{
    if (!s_ready || rate != TALK_MIC_RATE) return;
    int16_t *v = s_tapOut;
    if (n > 1024) n = 1024;                   /* mic.cpp reads MIC_HOP (1024) at most */
    const bool on = s_txOn, mon = s_monOn;
    __sync_synchronize();                     /* (what the over is was said before that) */
    /* the chain of the over's codec; with none on that of the next one's, or the app's while it listens */
    bool wide = false;
    if (s_txActive) wide = s_txCodecW == TALK_CODEC_OPUS;
    else if (on) wide = s_txCodec == TALK_CODEC_OPUS;
#if TALK_OPUS_TX
    else wide = s_nextWide && !mon;
#endif
    const int full = wide ? TALK_WIDE_N : TALK_FRAME_N;
    int m = chain(wide, pcm, n, v);
    if (on && !s_txActive) {                  /* an over begins */
        s_txCodecW = s_txCodec;
        s_txConvW = s_txConvI;
        s_txSessW = s_txSess;
        s_txSeqW = 0;
        /* Opus: silence in this read's place. Its first packet is full a read sooner, and the others know; what is said
         * comes when it would have */
        s_curN = wide ? m : 0;
        memset(s_cur, 0, (size_t)s_curN * sizeof *s_cur);
        s_monActive = false;
        s_txActive = true;
        return;
    }
    if (s_txActive) {
        if (!on || s_txSess != s_txSessW) {   /* it ends (a quick press: another one is on by now, and begins with the
                                               * next read): what is in the frame goes, with END */
            if (s_rHead - s_rTail >= RING) return;   /* (there is no room for that yet: with the next read) */
            emit(true, DEST_AIR);
            __sync_synchronize();             /* its last frame is in the ring before it is over */
            s_txActive = false;
            return;
        }
        for (int i = 0; i < m; ++i) {
            s_cur[s_curN++] = v[i];
            if (s_curN == full) emit(false, DEST_AIR);
        }
        return;
    }
    /* no over: the microphone to the app, while it asks (`talk app <s> mic`), never on the air */
    if (!mon) {
        s_monActive = false;
        return;
    }
    if (!s_monActive) {
        s_monActive = true;
        s_monSessW++;
        s_monSeqW = 0;
        s_curN = 0;
    }
    for (int i = 0; i < m; ++i) {
        s_cur[s_curN++] = v[i];
        if (s_curN == TALK_FRAME_N) emit(false, DEST_APP);
    }
}
#endif

/* ------------------------------------------------------------ the encoder's task */
#if TALK_OPUS_TX
/* A frame of the ring from one state to another, if it is in the first one (else is says which it is in). */
static bool slot_to(int i, uint8_t *is, uint8_t to)
{
    return __atomic_compare_exchange_n(&s_slot[i], is, to, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

/* (the loop's, as it makes one: none is here) */
void talk_opus_begins(void)
{
    s_packW = s_rTail;
    s_packSess = -1;
}

/* The frames are packed in their order: what Opus says of one goes by the ones before it. */
bool talk_opus_next(talk_opus_in_t *f)
{
    for (;;) {
        const uint32_t h = s_rHead;
        __sync_synchronize();
        if (s_packW == h) return false;
        const int i = s_packW % RING;
        const txslot_t *s = &s_ring[i];
        uint8_t is = SLOT_PCM;
        if (slot_to(i, &is, SLOT_TAKEN)) {
            if (s->sess != s_here) {
                f->pcm = s_pcm + i * TALK_WIDE_N;
                f->first = s->sess != s_packSess;
                s_packSess = s->sess;
                f->behind = (int)(h - s_packW) - 1;
                f->ms = s->ms;
                return true;
            }
            is = SLOT_TAKEN;                  /* the loop packs this one */
            slot_to(i, &is, SLOT_PCM);
        }
        ++s_packW;                            /* (not Opus's, or the loop's by now) */
    }
}

void talk_opus_packed(const uint8_t *packet, int n)
{
    const int i = s_packW % RING;
    uint8_t is = SLOT_TAKEN;
    if (slot_to(i, &is, SLOT_WRITES)) {       /* (else the loop has not waited for it) */
        txslot_t *s = &s_ring[i];
        talk_frame_t f = {};
        f.codec = TALK_CODEC_OPUS;
        f.sess = s->sess;
        f.seq = s->seq;
        f.flags = s->end ? TALK_F_END : 0;
        f.data = packet;
        f.ndata = n;
        s->len = (uint8_t)talk_frame_build(&f, s->body, sizeof s->body);
        __atomic_store_n(&s_slot[i], (uint8_t)SLOT_READY, __ATOMIC_RELEASE);
    }
    ++s_packW;
}
#endif

/* ------------------------------------------------------------ the app */
static bool app_on(uint32_t now) { return s_appUntil && (int32_t)(s_appUntil - now) > 0; }

/* A voice packet to the app (link_proto.h LINK_T_VOICE): over Bluetooth unless it is behind (the
 * frame is dropped, never queued), and over USB when a host reads it (as mic.cpp's live view). */
static void app_send(uint8_t kind, const uint8_t id[3], int8_t rssi, uint8_t ch, const uint8_t *body, int len)
{
    if (len < TALK_HDR_LEN || len > TALK_BODY2_MAX) return;   /* (a conversation's plain body is TALK_BODY2_MAX at most) */
    uint8_t pkt[LINK_OVERHEAD + 5 + TALK_BODY2_MAX];
    memcpy(pkt + LINK_HEADER, id, 3);
    pkt[LINK_HEADER + 3] = (uint8_t)rssi;
    pkt[LINK_HEADER + 4] = ch;
    memcpy(pkt + LINK_HEADER + 5, body, (size_t)len);
    int n = link_packet_seal(pkt, LINK_T_VOICE, kind, body[2], 5 + len);
    bool sent = false;
    if (rb_ble_ready()) {
        rb_ble_stats_t st;
        rb_ble_stats(&st);
        if (st.queued <= 3072 && rb_ble_room() >= (size_t)n + 1024) sent = rb_ble_packet(pkt, (size_t)n);
        if (!sent) s_appDrop++;
    }
    if (rb_out_usb_room() >= (size_t)n + 256) sent = rb_out_usb_packet(pkt, (size_t)n) || sent;
    if (sent) s_appSent++;
}

/* ------------------------------------------------------------ the radio */
uint8_t talk_channel(void)
{
    if (s_freq) return s_freq;
    uint8_t c = rbmesh_channel();
    return c ? c : 1;
}

uint16_t talk_mhz(void)
{
    uint8_t c = talk_channel();
    return c >= 1 && c <= 13 ? (uint16_t)(2407 + 5 * c) : 0;
}

static bool on_mesh_ch(void) { return talk_channel() == rbmesh_channel(); }

/* The C5 parked on TALK's channel, its word fresh, nothing failed on its way in (else this board's
 * own radio carries the over on the mesh's channel, and the screen says NO RADIO on another). */
static bool c5_ready(uint32_t now)
{
#if TALK_HAS_C5
    return s_c5Ms && now - s_c5Ms < 1500 && s_c5.on && !s_c5.err && s_c5.ch == talk_channel();
#else
    (void)now;
    return false;
#endif
}

int talk_radio(void)
{
    uint32_t now = millis();
    if (c5_ready(now) && talk_mesh_up()) return 2;
    if (on_mesh_ch() && talk_mesh_up()) return 1;
    return 0;
}

static void conv_str(uint8_t ck, const uint8_t id[3], char out[8])
{
    if (!ck) {
        out[0] = 0;
        return;
    }
    char h[7];
    hex_id(id, h);
    snprintf(out, 8, "%s%s", ck == TALK_CK_GRP ? "g" : "", h);
}

/* A frame to the air, of conversation c's over: sealed here and sent by the C5 when it is on TALK's
 * channel, else by this board's own radio when TALK rides the mesh's channel. An over in a conversation
 * goes as its version 2 frame, sealed under the conversation's key. False: no radio took it yet (try again). */
static bool tx_frame(const uint8_t *body, int len, uint32_t now, const conv_t &c)
{
    uint8_t sealed[TALK_BODY2_MAX + 32];
    if (c.ck) {
        uint8_t plain[TALK_BODY2_MAX + 4];
        int n = c.nokey ? 0 : talk_frame_to_conv(body, len, c.ck, c.to, plain, sizeof plain);
        n = n ? chat_voice_seal(c.vk, s_self, plain, n, c.epoch, nullptr, sealed, sizeof sealed) : 0;
        if (!n) {                             /* never in the clear: this one goes nowhere */
            s_tx2Drop++;
            return true;
        }
        body = sealed;
        len = n;
    }
#if TALK_HAS_C5
    if (c5_ready(now)) {
        uint8_t frame[256];
        uint8_t n = meshSealVoice(body, (uint8_t)len, frame);
        if (!n) return false;
        s_txLog[s_txLogI].sess = body[1];
        s_txLog[s_txLogI].seq = (uint16_t)(body[2] | body[3] << 8);
        s_txLog[s_txLogI].us = micros() | 1;
        s_txLogI = (s_txLogI + 1) % 32;
        shell_link_send(LINK_T_TALK, LINK_TALK_TX, body[2], frame, n);
        s_c5Sent++;
        rf_note(0, true);
        return true;
    }
#endif
    if (on_mesh_ch()) {
        if (!meshSendVoice(body, (uint8_t)len)) return false;
        rf_note(0, true);
        return true;
    }
    return false;
}

/* What the C5 says (shell.cpp's link parser): its state, and what it heard on TALK's channel. */
void shell_link_talk(uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    if (!ensure()) return;
    if (a == LINK_TALK_STATE && len >= 20) {     /* an older C5's is shorter: the rest stays 0 */
        memset(&s_c5, 0, sizeof s_c5);
        memcpy(&s_c5, p, len < (int)sizeof s_c5 ? len : sizeof s_c5);
        s_c5Ms = millis();
        if (!s_c5Ms) s_c5Ms = 1;
        return;
    }
    if (a == LINK_TALK_RX && len >= 2) {      /* opened by the mesh like its own (meshOnVoice) */
        s_c5Rx++;
        if (!meshInjectFrame(p + 1, (uint8_t)(len - 1), (int8_t)p[0], b)) s_c5Full++;
    }
}

/* One of this board's own frames, sent by the C5, heard back by its own radio (TALK on the mesh's
 * channel): the radio's part of the delay, measured frame by frame. */
void meshOnVoiceSelf(const uint8_t *body, uint8_t len)
{
    if (!s_ready || len < TALK_HDR_LEN) return;
    uint8_t sess = body[1];
    uint16_t seq = (uint16_t)(body[2] | body[3] << 8);
    uint32_t at = meshRxUs();
    for (auto &e : s_txLog) {
        if (!e.us || e.sess != sess || e.seq != seq) continue;
        uint32_t d = at - e.us;
        e.us = 0;
        s_selfN++;
        s_selfSum += d;
        if (d > s_selfMax) s_selfMax = d;
        if (!s_selfMin || d < s_selfMin) s_selfMin = d;
        return;
    }
    s_selfOther++;
}

/* ------------------------------------------------------------ heard */
/* Whether a voice that comes in is this board's to say, out of its own beeper: VOICE on, the buzzer not muted, and
 * nobody else says it, so one voice is never heard twice. An app listening to TALK does (unless it said it is
 * quiet); a conversation's goes to any app that is here, and it plays that one whatever it shows. Not behind the
 * boot clip, nor while the sound key beeps or listens. */
static bool voice_here(uint32_t now, bool conv)
{
#if PIEZO_VOICE
    if (!s_voice || !rbmesh_buzzer_on() || shell_booting() || skl_running()) return false;
    if (app_on(now)) return !talk_app_plays();
    return !(conv && (bool)Serial);
#else
    (void)now;
    (void)conv;
    return false;
#endif
}

void meshOnVoice(const uint8_t *nodeId, const uint8_t *body, uint8_t len)
{
    if (!ensure()) return;
    uint32_t now = millis();
    talk_frame_t f;
    uint8_t plain[TALK_BODY2_MAX + 4], ck = 0, cto[3] = { 0, 0, 0 };
    if (len && (body[0] >> 4) == TALK_WIRE_VER2) {   /* a conversation's: opened first (never the floor's otherwise) */
        int n = chat_voice_rx(nodeId, body, len, plain, sizeof plain);
        if (!n) {
            s_rx2Other++;
            return;
        }
        if (!talk_frame2_parse(plain, n, &f, &ck, cto)) {
            s_rxBad++;
            return;
        }
        body = plain;
        len = (uint8_t)n;
    } else if (!talk_frame_parse(body, len, &f)) {
        s_rxBad++;
        return;
    }
    int8_t rssi = meshRxRssi();
    if (f.codec == TALK_CODEC_TEST) {         /* `talk air` from another: counted, never forwarded */
        s_rxFrames++;
        s_rxTest++;
        rf_note(rssi, false);
        return;
    }
    /* a frame of the over coming in heard twice (this board's radio and the C5's): the copy goes */
    bool cur = s_rxOn && s_rxSess == f.sess && memcmp(s_rxId, nodeId, 3) == 0;
    int gap = 0, seen = TALK_SEEN_NEW;
    if (cur && (seen = talk_seen_add(&s_seen, f.seq, &gap)) == TALK_SEEN_COPY) {
        s_rxDup++;
        return;
    }
    s_rxFrames++;
    bool end = (f.flags & TALK_F_END) != 0;
    int r = talk_floor_rx(&s_floor, nodeId, f.sess, f.seq, end, now);
    if (r == TALK_RX_YIELD) {                 /* they began first: ours ends here */
        s_txOn = false;
        s_yields++;
        ev("yield");
    }
    if (r == TALK_RX_IGNORE) {
        s_rxIgn++;
        return;
    }
    if (on_mesh_ch()) meshHoldRadio(1500);    /* this board's radio hears it: it stays on the channel */
    rf_note(rssi, false);
    if (rssi) {
        s_rssi = rssi;
        s_rssiMs = now;
    }
    if (!cur) {                               /* an over comes in: who, when, its chirp */
        s_rxOn = true;
        s_rxSess = f.sess;
        memcpy(s_rxId, nodeId, 3);
        talk_seen_start(&s_seen, f.seq);
        seen = talk_seen_add(&s_seen, f.seq, &gap);
        s_rxOvers++;
        s_overMs = now;
        memcpy(s_lastId, nodeId, 3);
        s_haveLast = true;
        conv_str(ck, ck == TALK_CK_DM ? nodeId : cto, s_rxConv);   /* a direct message's: with its talker */
        s_rxVoice = piezo_voice_next(nodeId);
        tone_after(TONE_IN, now);
        char e[80], hid[7];
        hex_id(nodeId, hid);
        snprintf(e, sizeof e, ",\"from\":\"%s\",\"sess\":%u,\"seq\":%u,\"rssi\":%d,\"conv\":\"%s\"", hid, f.sess, f.seq, rssi, s_rxConv);
        ev("rxstart", e);
    }
    if (seen == TALK_SEEN_NEW) s_rxLost += (uint32_t)gap;
    else if (s_rxLost) s_rxLost--;            /* late, not lost after all */
    if (!talk_frame_samples(&f) && !end) s_rxOther++;   /* not ADPCM: Opus, an app's microphone or a Recon's */
    /* a conversation's voice is this board's own to hear: to the app whatever view it shows */
    if (app_on(now) || ck) app_send(LINK_VOICE_HEARD, nodeId, rssi, talk_channel(), body, len);
    if (voice_here(now, ck != 0)) piezo_voice_frame(f, s_rxVoice);
}

/* ------------------------------------------------------------ the loop */
static void send_end_alone(uint8_t codec, uint8_t sess, uint16_t seq, uint32_t now, const conv_t &c)
{
    talk_frame_t f = {};
    f.codec = codec;
    f.sess = sess;
    f.seq = seq;
    f.flags = TALK_F_END;
    talk_adpcm_init(&f.st);
    uint8_t b[TALK_HDR_LEN + TALK_ADPCM_HDR];
    int n = talk_frame_build(&f, b, sizeof b);
    if (n) tx_frame(b, n, now, c);
}

/* An over of this board's microphone that has begun, or whose frames are not all gone (the app's to hear are not one). */
static bool own_over(void)
{
    return s_txOn || s_txActive || (s_rTail != s_rHead && s_ring[s_rTail % RING].dest == DEST_AIR);
}

#if TALK_OPUS_TX
/* Opus is for the next over: not switched off, and the encoder kept up with the last one or the one before. */
static bool opus_next(void)
{
    if (s_slow >= SLOW_OVERS && ms_since(millis(), s_slowMs, 1000) > SLOW_REST) s_slow = SLOW_OVERS - 1;
    return s_opus && s_slow < SLOW_OVERS;
}
#endif

/* The codec of the over that begins: Opus, if its encoder can be had. */
static uint8_t own_codec(void)
{
#if TALK_OPUS_TX
    if (s_here == s_floor.tx_sess) s_here = -1;   /* (the same number, 256 overs ago) */
    if (opus_next() && talk_opus_start()) return TALK_CODEC_OPUS;
    if (s_opus) s_asAdpcm++;
#endif
    return TALK_CODEC_ADPCM;
}

#if TALK_OPUS_TX
/* A frame that cannot wait for the encoder: the loop packs it as ADPCM, and all that comes after it in this over. If
 * some of it went as Opus that over is ended, and the rest goes as one of its own: one over is one codec. */
static void pack_here(txslot_t *s, const int16_t *pcm, uint32_t now)
{
    here_t *p = s_hereP;
    if (s_here != s->sess) {
        const bool slow = talk_opus_here();
        talk_opus_stop();
        s_asAdpcm++;
        if (slow) s_slow++, s_slowMs = now;
        s_here = p->sess = s->sess;
        talk_half_init(&p->half);
        talk_adpcm_init(&p->enc);
        if (s->seq) {
            if (!s_echo) send_end_alone(TALK_CODEC_OPUS, s->sess, s->seq, now, s_conv[s->conv]);
            p->sess = s->sess ^ 0x80;         /* (far from any over of late) */
        }
        Serial.printf("TALK: %s: this over goes %sas ADPCM\n", slow ? "Opus's encoder is behind" : "no memory for Opus's encoder",
                      s->seq ? "on " : "");
    }
    for (int i = 0; i < TALK_FRAME_N; i += 32) {
        talk_half_run(&p->half, pcm + 2 * i, 64, p->x);
        for (int k = 0; k < 32; ++k) {
            const float y = p->x[k] * 32767.0f;
            p->v[i + k] = (int16_t)(y > 32767.0f ? 32767.0f : y < -32767.0f ? -32767.0f : y);
        }
    }
    talk_frame_t f = {};
    f.codec = TALK_CODEC_ADPCM;
    f.sess = p->sess;
    f.seq = s->seq;
    f.flags = s->end ? TALK_F_END : 0;
    f.st = p->enc;
    talk_adpcm_encode(&p->enc, p->v, TALK_FRAME_N, p->data);
    f.data = p->data;
    f.ndata = TALK_FRAME_N / 2;
    s->len = (uint8_t)talk_frame_build(&f, s->body, sizeof s->body);
}
#endif

/* The frame at the ring's end is one that can go: true. False: the encoder has it yet, next pass. */
static bool slot_ready(int i, uint32_t now)
{
#if TALK_OPUS_TX
    uint8_t is = __atomic_load_n(&s_slot[i], __ATOMIC_ACQUIRE);
    txslot_t *s = &s_ring[i];
    if (is != SLOT_READY) {
        if (s_here != s->sess && talk_opus_here() && ms_since(now, s->ms, 1000) < SLOW_MS) return false;
        while ((is == SLOT_PCM || is == SLOT_TAKEN) && !slot_to(i, &is, SLOT_HERE)) {}
        if (is == SLOT_WRITES) return false;                          /* (it is done just now after all) */
    }
    /* (the encoder may have had one more done before it knew that its over goes on without it) */
    if (is == SLOT_READY && (s_here != s->sess || (s->body[0] & 15) != TALK_CODEC_OPUS)) return true;
    pack_here(s, s_pcm + i * TALK_WIDE_N, now);
    __atomic_store_n(&s_slot[i], (uint8_t)SLOT_READY, __ATOMIC_RELEASE);
#else
    (void)i;
    (void)now;
#endif
    return true;
}

static void echo_store(const txslot_t *s)
{
    if (!s_echoBody) {
        s_echoBody = (uint8_t(*)[TALK_BODY_MAX])ps(ECHO_MAX * TALK_BODY_MAX);
        s_echoLen = (uint8_t *)ps(ECHO_MAX);
        if (!s_echoBody || !s_echoLen) return;
    }
    if (s->seq == 0) s_echoN = 0;             /* a new over */
    if (s_echoN && s_echoN < ECHO_MAX && s_echoBody[s_echoN - 1][1] != s->body[1]) s_echoBody[s_echoN - 1][4] |= TALK_F_END;   /* (pack_here) */
    if (s_echoN < ECHO_MAX) {
        memcpy(s_echoBody[s_echoN], s->body, s->len);
        s_echoLen[s_echoN] = s->len;
        s_echoN++;
    }
    if (s->end) {                             /* to the app, or the beeper, from the next pass, a frame each 40 ms */
        s_echoPlay = 0;
        s_echoAt = millis() + 150;
    }
}

static void echo_tick(uint32_t now)
{
    if (!s_echoBody || s_echoPlay >= s_echoN || !s_echoAt || (int32_t)(now - s_echoAt) < 0) return;
    /* the last stored frame always carries END: an over cut at ECHO_MAX still ends */
    bool last = s_echoPlay == s_echoN - 1;
    uint8_t *b = s_echoBody[s_echoPlay];
    if (last) b[4] |= TALK_F_END;
    static uint8_t over, sess;
    if (!s_echoPlay || b[1] != sess) over = piezo_voice_next(s_self);
    sess = b[1];
    talk_frame_t f;
    if (app_on(now)) app_send(LINK_VOICE_HEARD, s_self, 0, talk_channel(), b, s_echoLen[s_echoPlay]);
    if (voice_here(now, false) && talk_frame_parse(b, s_echoLen[s_echoPlay], &f)) piezo_voice_frame(f, over);
    s_echoPlay++;
    s_echoAt = last ? 0 : s_echoAt + TALK_FRAME_MS;
}

/* `talk air`: one test frame whose sealed size is the class asked for, on this board's own radio */
static void air_tick(uint32_t now)
{
    if (s_airLeft <= 0 || (int32_t)(now - s_airAt) < 0) return;
    talk_frame_t f = {};
    f.codec = TALK_CODEC_TEST;
    f.seq = s_airSeq++;
    f.ndata = s_airBody - TALK_HDR_LEN;
    uint8_t b[TALK_BODY_MAX + 48];
    int n = talk_frame_build(&f, b, sizeof b);
    if (n && meshSendVoice(b, (uint8_t)n)) s_airLeft--;
    s_airAt = now + TALK_FRAME_MS;
}

static const char *state_name(int s);

/* The conversation of the over on now: the one going out, or the one coming in ("" the fleet's). */
static const char *talk_conv(void)
{
    if (!s_ready) return "";
    if (s_floor.state == TALK_TX) return s_txConv;
    if (s_floor.state == TALK_RX || s_floor.state == TALK_BUSY) return s_rxConv;
    return "";
}

void talk_chirp_chat(void)
{
    if (ensure()) tone(TONE_CHAT);
}

void talk_service(void)
{
    chat_service();                           /* CHAT's copies still to go (chat.cpp) */
    if (!ensure()) return;
    uint32_t now = millis();
    piezo_voice_service(now);                 /* a voice said: what it took is given back */
    tone_tick(now);

    /* the app's lease: over, its press with it */
    if (s_appUntil && !app_on(now)) {
        s_appUntil = 0;
        s_appMic = false;
        s_ptt &= ~TALK_BY_APP;
    }
    /* the app keyed an over and its frames stopped (it went away): the over ends */
    if (s_appOver && now - s_appUpMs > 600) s_ptt &= ~TALK_BY_APP;
    s_monOn = TALK_HAS_MIC && app_on(now) && s_appMic;

    /* the presses: the floor decides */
    bool want = s_ptt != 0;
    if (want != s_floor.ptt) {
        if (coscan_batt_quiet) coscan_batt_quiet();   /* the transmitter's load on or off: no charger to the battery meter */
        bool wasRefused = s_floor.refused;
        if (talk_floor_ptt(&s_floor, want, now)) {
            piezo_voice_stop();               /* what is still being said of the last one: this board talks now */
            s_later = -1;
            s_txOvers++;
            s_overMs = now;
            /* the over's conversation: the press's (its key taken now, for the whole over) */
            s_txConvI = (uint8_t)((s_txConvI + 1) % (sizeof s_conv / sizeof *s_conv));
            conv_t &c = s_conv[s_txConvI];
            c.ck = s_pressCk;
            memcpy(c.to, s_pressTo, 3);
            c.nokey = c.ck && chat_voice_tx(c.ck, c.to, c.vk, &c.epoch) != 1;
            if (c.nokey) Serial.println("ERR talk: that conversation's key is not here now: nothing of this over goes");
            conv_str(c.ck, c.to, s_txConv);
            char e[80];
            if (s_ptt == TALK_BY_APP) {       /* the app's microphone: its frames (`talk up`) go out */
                s_appOver = true;
                s_appEnded = false;
                s_appSeq = 0;
                s_appUpMs = now;
                snprintf(e, sizeof e, ",\"sess\":%u,\"src\":\"app\",\"ch\":%u,\"conv\":\"%s\"", s_floor.tx_sess, talk_channel(), s_txConv);
            } else {
                s_txSess = s_floor.tx_sess;
                s_txCodec = own_codec();
                __sync_synchronize();         /* what the over is, before it is on */
                s_txOn = true;
#if TALK_HAS_MIC
                mic_want(MIC_BY_TALK, true);
#endif
                snprintf(e, sizeof e, ",\"sess\":%u,\"ch\":%u,\"codec\":%u,\"conv\":\"%s\"", s_floor.tx_sess, talk_channel(), s_txCodec, s_txConv);
            }
            ev("txstart", e);
        }
        if (want && s_floor.refused && !wasRefused) tone(TONE_BUSY);
        if (!want && s_txOn) {
            s_txOn = false;
            ev("txstop");
        }
    }
    if (s_txOn && s_floor.state != TALK_TX) s_txOn = false;   /* given way (meshOnVoice) */
    if (s_appOver && (!want || s_floor.state != TALK_TX)) {    /* the app's over is done: its END */
        if (!s_appEnded) send_end_alone(TALK_CODEC_ADPCM, s_floor.tx_sess, s_appSeq, now, s_conv[s_txConvI]);
        s_appOver = false;
        ev("txend", ",\"src\":\"app\"");
    }

    /* the C5 on TALK's channel while TALK is open anywhere (this screen, an app's view, an over),
     * and while another's over is heard here and a while after it: the rest of that over and the
     * reply come by the C5's radio. This board's own shares its time with the phone's Bluetooth:
     * with the C5 elsewhere it caught 4 to 7 of a conversation's 12 frames, with it 12. */
#if TALK_HAS_C5
    {
        if (s_floor.state == TALK_RX || s_floor.state == TALK_BUSY) s_c5HeardAt = ms_stamp(now);
        bool heard = s_c5HeardAt && now - s_c5HeardAt < TALK_C5_HEARD_MS;
        bool c5 = s_screen || app_on(now) || own_over() || s_appOver || heard;
        uint8_t ch = talk_channel();
        if (c5) {
            if (!s_c5Want || now - s_c5OnAt >= 1000 || ch != s_c5Ch) {   /* its lease, and a new channel at once */
                /* what the C5 hears comes back on the mesh's channel too: this board's own radio
                 * shares its time with the phone's Bluetooth and misses frames, the C5's does not.
                 * A frame both heard is a copy: the mesh's replay window drops a sealed one, the
                 * over's window (meshOnVoice) one in the clear. */
                link_talk_on_t on = { LINK_TALK_F_RX };
                shell_link_send(LINK_T_TALK, LINK_TALK_ON, ch, (const uint8_t *)&on, (int)sizeof on);
                s_c5OnAt = now;
                s_c5Ch = ch;
                s_c5Want = true;
            }
        } else if (s_c5Want) {
            shell_link_send(LINK_T_TALK, LINK_TALK_OFF, 0, NULL, 0);
            s_c5Want = false;
        }
    }
#endif

    /* the microphone's frames: to the air, kept for ECHO, or to the app's ears */
    while (s_rTail != s_rHead) {
        txslot_t *s = &s_ring[s_rTail % RING];
        __sync_synchronize();
        if (!slot_ready(s_rTail % RING, now)) break;   /* the encoder has it */
        if (s->dest == DEST_APP) {            /* the microphone for the app only */
            if (app_on(now)) app_send(LINK_VOICE_MINE, s_self, 0, 0, s->body, s->len);
            s_rTail = s_rTail + 1;
            continue;
        }
        /* its age: the microphone's task stamps it on its own core, so one stamped after this pass
         * read the clock is 0 ms old (as an unsigned difference it was 49 days: "stale" when the
         * radio's queue was full, and the latency's maximum ruined) */
        int32_t age = (int32_t)(now - s->ms);
        if (age < 0) age = 0;
        bool ok;
        if (s_echo) {
            echo_store(s);
            ok = true;
        } else {
            ok = tx_frame(s->body, s->len, now, s_conv[s->conv]);
        }
        if (!ok) {
            if (talk_radio() == 0) s_txNoRadio++;
            else if (age > STALE_MS) s_txStale++;
            else break;                       /* the radio's queue is full: next pass */
        } else if (!s_echo) {
            s_txSent++;
            s_capSum += (uint32_t)age;
            s_capN++;
            if ((uint32_t)age > s_capMax) s_capMax = (uint32_t)age;
            if (s->seq == 0) ev("txfirst");
        }
        s_floor.tx_seq = (uint16_t)(s->seq + 1);
        if (s->end) {
            s_endAgainAt = now + 40;
            s_endSess = s->body[1];           /* the frame's own over */
            s_endCodec = s->body[0] & 15;
            s_endConv = s->conv;
            s_endSeq = (uint16_t)(s->seq + 1);
#if TALK_OPUS_TX
            if (s_endCodec == TALK_CODEC_OPUS) s_slow = 0;   /* a whole one: the encoder keeps up */
#endif
            ev("txend");
        }
        s_rTail = s_rTail + 1;
    }
    if (s_endAgainAt && (int32_t)(now - s_endAgainAt) >= 0) {   /* the END again, alone: one copy lost is no matter */
        if (!s_echo) send_end_alone(s_endCodec, s_endSess, s_endSeq, now, s_conv[s_endConv]);
        s_endAgainAt = 0;
    }
#if TALK_OPUS_TX
    s_nextWide = opus_next();
    if (talk_opus_here() && !own_over()) talk_opus_stop();   /* the last frame is packed, and gone */
    talk_opus_service(now);
#endif

    /* an over heard is done: its roger (its END came) or a low blip (it just stopped) */
    int was = s_floor.state;
    bool ended = s_floor.rx_ended;
    talk_floor_tick(&s_floor, now);
    if (was != s_floor.state && (was == TALK_RX || was == TALK_BUSY)) {
        s_endedMs = now;
        s_rxOn = false;
        piezo_voice_end(s_rxVoice);
        tone_after(ended ? TONE_ROGER : TONE_LOST, now);
        ev(ended ? "rxend" : "rxlost");
    }

    echo_tick(now);
    air_tick(now);

    /* this board's radio stays on the mesh's channel while TALK rides it and is in use */
    static uint32_t holdAt;
    if (talk_holds_radio() && now - holdAt >= 400) {
        holdAt = now;
        meshHoldRadio(1500);
    }
#if TALK_HAS_MIC
    /* the microphone: while the screen is open, an over goes out, or the app hears it; never while the
     * beeper says what was heard: one side talks at a time */
    static bool micOn;
    bool mic = s_txOn || s_txActive || ((s_screen || s_monOn) && !piezo_voice_busy());
    if (mic != micOn) {
        micOn = mic;
        mic_want(MIC_BY_TALK, mic);
    }
#endif
    /* the app hears of every change of who talks, and of the channel */
    if (app_on(now)) {
        char peer[7], t[200];
        talk_peer(peer);
        snprintf(t, sizeof t,
                 "{\"state\":\"%s\",\"refused\":%d,\"peer\":\"%s\",\"src\":\"%s\",\"ch\":%u,\"mhz\":%u,\"radio\":%d,\"enc\":%d,"
                 "\"cipher\":\"%s\",\"conv\":\"%s\",\"opus\":1}",
                 state_name(talk_state()), talk_refused() ? 1 : 0, peer, s_appOver ? "app" : "dev", talk_channel(), talk_mhz(),
                 talk_radio(), talk_sealed() ? 1 : 0, cipher_name(), talk_conv());
        if (strcmp(t, s_stShown)) {
            snprintf(s_stShown, sizeof s_stShown, "%s", t);
            Serial.printf("TALKST %s\n", t);
        }
    }
}

/* ------------------------------------------------------------ the calls */
bool talk_has_c5(bool *phone)
{
#if TALK_HAS_C5
    *phone = app_on(millis()) && !s_screen && !s_txOn && !s_txActive;
    return s_c5Want;
#else
    *phone = false;
    return false;
#endif
}

void talk_screen(bool open)
{
    s_screen = open;
    if (!open) s_ptt &= ~(TALK_BY_SCREEN | TALK_BY_BUTTON);   /* leaving the screen lets go of its presses */
}

/* The top button keys an over now (TALK's push to talk): shell.cpp's 5 s restart hold leaves it be. */
bool talk_button_keyed(void) { return (s_ptt & TALK_BY_BUTTON) != 0; }

void talk_ptt(int who, bool down)
{
#if !TALK_HAS_MIC
    who &= TALK_BY_APP;                       /* no microphone here: only the app's press means anything */
#endif
    if (down && (who & (TALK_BY_SCREEN | TALK_BY_BUTTON))) s_pressCk = 0;   /* this board's own button: the fleet's */
    if (down) s_ptt |= who;
    else s_ptt &= ~who;
}

int talk_state(void) { return s_ready ? s_floor.state : TALK_IDLE; }
bool talk_refused(void) { return s_ready && s_floor.refused; }
void talk_peer(char out[7])
{
    if (!s_ready) {
        out[0] = 0;
        return;
    }
    if (s_floor.state == TALK_RX || s_floor.state == TALK_BUSY) hex_id(s_floor.rx_id, out);
    else if (s_haveLast) hex_id(s_lastId, out);
    else out[0] = 0;
}
uint32_t talk_over_ms(void) { return s_overMs ? millis() - s_overMs : 0; }
uint32_t talk_ago_ms(void) { return s_endedMs ? millis() - s_endedMs : 0; }
float talk_level(void)
{
    if (!s_ready) return 0.0f;
    if (s_txOn || s_txActive) {
        float l = s_txLevel * 2.0f;           /* the voice out peaks about at 0.5 */
        return l > 1.0f ? 1.0f : l;
    }
    int8_t r = talk_rssi();                   /* -100 dBm nothing, -40 dBm full */
    if (!r) return 0.0f;
    float l = (r + 100) / 60.0f;
    return l < 0.0f ? 0.0f : l > 1.0f ? 1.0f : l;
}
bool talk_tx_from_app(void) { return s_ready && s_appOver; }
uint8_t talk_freq(void) { return s_freq; }
bool talk_set_freq(uint8_t f)
{
    if (f > 11 || (!TALK_HAS_C5 && f)) return false;
    if (!ensure()) return false;
    if (f == s_freq) return true;
    s_freq = f;
    save();
    char e[24];
    snprintf(e, sizeof e, ",\"ch\":%u", talk_channel());
    ev("freq", e);
    return true;
}
bool talk_mesh_up(void) { return rbmesh_state() == RBM_UP; }
bool talk_sealed(void) { return meshSealed(); }
bool talk_muted(void) { return !rbmesh_buzzer_on(); }
bool talk_chirp(void) { return s_chirp; }
void talk_set_chirp(bool on)
{
    s_chirp = on;
    if (ensure()) save();
}
bool talk_voice(void) { return s_voice; }
bool talk_app_plays(void) { return app_on(millis()) && !s_appQuiet; }
void talk_set_voice(bool on)
{
    s_voice = on;
    if (!on) piezo_voice_stop();
    if (ensure()) save();
}
int8_t talk_rssi(void) { return s_rssiMs && millis() - s_rssiMs < 2000 ? s_rssi : 0; }
/* rb_ble.cpp's hold: no BLE scan on this board's own radio while an over comes in or goes out on
 * the mesh's channel, nor for a moment after (its END, its stragglers). A scan takes most of the
 * radio's time, and a Long Range frame is about 10 ms on the air: the frames that met a scan's
 * window were lost (an OUI SPY heard about one in eight of a Recon's go missing). */
static uint32_t s_airUntil;
bool talk_voice_air(void)
{
    if (!s_ready || !on_mesh_ch()) return false;
    uint32_t now = millis();
    bool live = own_over() || s_appOver || s_floor.state == TALK_RX || s_floor.state == TALK_BUSY;
    if (live) s_airUntil = ms_stamp(now);
    return live || (s_airUntil && now - s_airUntil < 600);
}
/* ... and while a picture goes out or comes in (chat.cpp): its pieces met the scans' windows the
 * same way (an OUI SPY that scanned heard 29 of a picture's 75 pieces). */
bool talk_wants_air(void) { return talk_voice_air() || chat_wants_air(); }

bool talk_holds_radio(void)
{
    if (chat_wants_air()) return true;   /* a picture going out or coming in (chat.cpp holds it) */
    if (!s_ready || !on_mesh_ch()) return false;
    return s_screen || own_over() || s_appOver || s_floor.state == TALK_RX || s_floor.state == TALK_BUSY ||
           s_airLeft > 0 || s_endAgainAt != 0;
}

/* ------------------------------------------------------------ the console */
static const char *state_name(int s)
{
    return s == TALK_TX ? "tx" : s == TALK_RX ? "rx" : s == TALK_BUSY ? "busy" : "idle";
}

#if TALK_OPUS_TX
static __attribute__((noinline)) String own_line(void)
{
    char t[80], enc[240];
    talk_opus_numbers(enc, sizeof enc);
    snprintf(t, sizeof t, "\"own\":{\"codec\":\"%s\",\"slow\":%u,\"adpcm\":%lu,\"enc\":", s_opus ? "opus" : "adpcm", s_slow, (unsigned long)s_asAdpcm);
    String s = t;
    s += enc;
    s += "},";
    return s;
}
#endif

/* (Not inlined: the loop's stack is 8 KB, and `talk up` has a long way to go from talk_console.) */
static __attribute__((noinline)) void status_line(void)
{
    char peer[7];
    talk_peer(peer);
    String air = "{";
    static const int k_cls[4] = { 64, 128, 192, 250 };
    for (int c = 0; c < 4; ++c) {
        uint32_t n = 0, avg = 0, mx = 0;
        meshVoiceAir(c, &n, &avg, &mx);
        char t[48];
        snprintf(t, sizeof t, "%s\"%d\":[%lu,%lu,%lu]", c ? "," : "", k_cls[c], (unsigned long)n, (unsigned long)avg,
                 (unsigned long)mx);
        air += t;
    }
    air += "}";
    uint32_t now = millis();
    float lvl = s_tx->level, gain = s_tx->gain;
    bool gate = s_tx->open;
    String own;
#if TALK_OPUS_TX
    if (s_wideOn) lvl = s_wide->level, gain = s_wide->gain, gate = s_wide->open;
    own = own_line();
#endif
    Serial.printf("TALK {\"state\":\"%s\",\"refused\":%d,\"peer\":\"%s\",\"conv\":\"%s\",\"conv2\":[%lu,%lu],\"opus\":1,\"freq\":%u,\"ch\":%u,\"mhz\":%u,\"radio\":%d,\"enc\":%d,\"cipher\":\"%s\","
                  "\"mesh\":%d,\"chirp\":%d,%s\"muted\":%d,\"echo\":%d,\"rssi\":%d,"
                  "\"tx\":{\"overs\":%lu,\"sent\":%lu,\"full\":%lu,\"stale\":%lu,\"noradio\":%lu,\"yield\":%lu,\"cap2q\":[%lu,%lu]},"
                  "\"rx\":{\"overs\":%lu,\"frames\":%lu,\"lost\":%lu,\"dup\":%lu,\"bad\":%lu,\"ign\":%lu,\"other\":%lu,\"test\":%lu},"
                  "\"c5\":{\"on\":%d,\"ch\":%u,\"age\":%ld,\"lr\":%u,\"err\":%u,\"tx\":%lu,\"txfail\":%lu,\"rx\":%lu,\"rxdrop\":%lu,"
                  "\"air\":[%u,%u],\"mode0\":%u,\"band\":%u,\"proto\":%u,\"e\":{\"mode\":%d,\"band\":%d,\"start\":%d,\"chan\":%d,\"proto\":%d,\"init\":%d,\"peer\":%d,\"rate\":%d,\"send\":%d},\"sent\":%lu,\"heard\":%lu,\"full\":%lu,\"skip\":%lu,"
                  "\"self\":[%lu,%lu,%lu,%lu,%lu]},\"air\":%s,"
                  "\"mic\":{\"level\":%.1f,\"gain\":%.1f,\"gate\":%d},%s\"ui\":[%lu,%lu,%lu],"
                  "\"app\":{\"on\":%d,\"mic\":%d,\"over\":%d,\"sent\":%lu,\"drop\":%lu,\"up\":%lu,\"upfull\":%lu,\"upbad\":%lu,"
                  "\"upidle\":%lu}}\n",
                  state_name(talk_state()), talk_refused() ? 1 : 0, peer, talk_conv(), (unsigned long)s_rx2Other, (unsigned long)s_tx2Drop,
                  s_freq, talk_channel(), talk_mhz(), talk_radio(),
                  talk_sealed() ? 1 : 0, cipher_name(), talk_mesh_up() ? 1 : 0, s_chirp ? 1 : 0,
                  !PIEZO_VOICE ? "" : s_voice ? "\"voice\":1," : "\"voice\":0,", talk_muted() ? 1 : 0, s_echo ? 1 : 0, talk_rssi(),
                  (unsigned long)s_txOvers, (unsigned long)s_txSent, (unsigned long)s_txDropFull, (unsigned long)s_txStale,
                  (unsigned long)s_txNoRadio, (unsigned long)s_yields, (unsigned long)(s_capN ? s_capSum / s_capN : 0),
                  (unsigned long)s_capMax, (unsigned long)s_rxOvers, (unsigned long)s_rxFrames, (unsigned long)s_rxLost,
                  (unsigned long)s_rxDup, (unsigned long)s_rxBad, (unsigned long)s_rxIgn, (unsigned long)s_rxOther, (unsigned long)s_rxTest, s_c5.on,
                  s_c5.ch, s_c5Ms ? (long)(now - s_c5Ms) : -1L, s_c5.lr, s_c5.err, (unsigned long)s_c5.tx, (unsigned long)s_c5.txfail,
                  (unsigned long)s_c5.rx, (unsigned long)s_c5.rxdrop, s_c5.air_us, s_c5.air_max_us, s_c5.mode0, s_c5.band, s_c5.proto, s_c5.e_mode, s_c5.e_band, s_c5.e_start,
                  s_c5.e_chan, s_c5.e_proto, s_c5.e_init, s_c5.e_peer, s_c5.e_rate, s_c5.e_send, (unsigned long)s_c5Sent,
                  (unsigned long)s_c5Rx, (unsigned long)s_c5Full, (unsigned long)meshInjSkipped(), (unsigned long)s_selfN,
                  (unsigned long)(s_selfN ? s_selfSum / s_selfN : 0), (unsigned long)s_selfMin, (unsigned long)s_selfMax,
                  (unsigned long)s_selfOther, air.c_str(), 20.0f * log10f(lvl + 1e-6f), 20.0f * log10f(gain), gate ? 1 : 0, own.c_str(),
                  (unsigned long)g_talk_draw_us,
                  (unsigned long)g_talk_push_us, (unsigned long)g_talk_gap_ms, app_on(now) ? 1 : 0, s_appMic ? 1 : 0,
                  s_appOver ? 1 : 0, (unsigned long)s_appSent, (unsigned long)s_appDrop, (unsigned long)s_upSent,
                  (unsigned long)s_upFull, (unsigned long)s_upBad, (unsigned long)s_upIdle);
}

/* `talk up <base64>`: one frame of the app's microphone, onto the air in the app's over (IMA
 * ADPCM with its own state, or Opus, carried as it is; this device stamps the over and the
 * number). No answer: twenty-five come a second. */
static void app_up(const String &b64)
{
    uint8_t body[TALK_BODY_MAX + 4];
    size_t n = 0;
    talk_frame_t f;
    if (mbedtls_base64_decode(body, sizeof body, &n, (const unsigned char *)b64.c_str(), b64.length()) != 0 || n > TALK_BODY_MAX ||
        !talk_frame_parse(body, (int)n, &f) || (f.codec != TALK_CODEC_ADPCM && f.codec != TALK_CODEC_OPUS)) {
        s_upBad++;
        return;
    }
    if (!s_appOver) {                         /* not keyed (refused, or let go): not sent */
        s_upIdle++;
        return;
    }
    uint32_t now = millis();
    s_appUpMs = now;
    body[1] = s_floor.tx_sess;
    body[2] = (uint8_t)(s_appSeq & 0xff);
    body[3] = (uint8_t)(s_appSeq >> 8);
    if (tx_frame(body, (int)n, now, s_conv[s_txConvI])) s_upSent++;
    else s_upFull++;                          /* no radio took it: this one goes, the over goes on */
    s_appSeq++;
    s_floor.tx_seq = s_appSeq;
    if (f.flags & TALK_F_END) {               /* the app's last: the over ends with it */
        s_appEnded = true;
        s_ptt &= ~TALK_BY_APP;
    }
}

static bool on_off(const String &a, bool *out)
{
    if (a == "on" || a == "1") { *out = true; return true; }
    if (a == "off" || a == "0") { *out = false; return true; }
    return false;
}

/* `on|off [all|NODEID|gGROUP]`: the press, and the conversation its over talks in (ck 0: the
 * fleet's, as with nothing after it). False when it is not one. */
static bool press_args(String b, bool *on, uint8_t *ck, uint8_t to[3])
{
    String t;
    int sp = b.indexOf(' ');
    if (sp > 0) {
        t = b.substring(sp + 1);
        t.trim();
        b = b.substring(0, sp);
    }
    if (!on_off(b, on)) return false;
    *ck = 0;
    memset(to, 0, 3);
    if (!t.length() || t == "all" || t == "*") return true;
    bool grp = t[0] == 'g' || t[0] == 'G';
    String h = grp ? t.substring(1) : t;
    if (h.length() != 6) return false;
    for (int i = 0; i < 3; ++i) {
        char two[3] = { h[2 * i], h[2 * i + 1], 0 }, *end = nullptr;
        long v = strtol(two, &end, 16);
        if (*end) return false;
        to[i] = (uint8_t)v;
    }
    *ck = grp ? TALK_CK_GRP : TALK_CK_DM;
    return !(*ck == TALK_CK_DM && memcmp(to, s_self, 3) == 0);
}

/* A press in conversation (ck, to): its key here, else why not (an ERR line) and no press. */
static bool press_conv_ok(uint8_t ck, const uint8_t to[3])
{
    if (!ck) return true;
    uint8_t vk[32];
    uint16_t ep;
    int r = chat_voice_tx(ck, to, vk, &ep);
    memset(vk, 0, sizeof vk);
    if (r == 1) return true;
    if (r == -2)
        Serial.printf("ERR talk: %02X%02X%02X did not answer for a post-quantum key (out of range, or firmware from before): "
                      "nothing goes to it\n", to[0], to[1], to[2]);
    else
        Serial.println(r == 0 ? "ERR talk: no key for that yet: asked for it, talk again in a moment"
                              : "ERR talk: that is not a conversation this board can talk in (no key of its own)");
    return false;
}

#if PIEZO_VOICE
#define TALK_VOICE_USE "voice on|off | "
#else
#define TALK_VOICE_USE ""
#endif
#if TALK_OPUS_TX
#define TALK_CODEC_USE "codec [opus|adpcm|time [0-10]] | "
#else
#define TALK_CODEC_USE ""
#endif

bool talk_console(const String &verb, const String &rest)
{
    if (verb != "talk") return false;
    if (!ensure()) {
        Serial.println("ERR talk: no memory");
        return true;
    }
    String a = rest, b;
    a.trim();
    int sp = a.indexOf(' ');
    if (sp > 0) {
        b = a.substring(sp + 1);
        b.trim();
        a = a.substring(0, sp);
    }
    bool on = false;
    if (!a.length()) {
        status_line();
        return true;
    }
    if (a == "up") {                          /* the app's microphone: one frame, no answer */
        app_up(b);
        return true;
    }
    if (a == "app") {                         /* talk app <s> [quiet] [mic]: voice to the app for s seconds */
        bool mic = b.endsWith("mic");
        bool quiet = b.indexOf("quiet") > 0;  /* it does not play it: this board's beeper may (voice_here) */
        long secs = b.toInt();
        if (!b.length() || !isDigit(b[0]) || secs < 0) {
            Serial.println("ERR usage: talk app <seconds, 0 stops> [quiet] [mic]");
            return true;
        }
        if (secs > 30) secs = 30;
        if (!secs) {
            s_appUntil = 0;
            s_appMic = false;
            s_ptt &= ~TALK_BY_APP;
        } else {
            uint32_t was = s_appUntil;
            s_appUntil = millis() + (uint32_t)secs * 1000u;
            if (!s_appUntil) s_appUntil = 1;
            if (!was) s_stShown[0] = 0;       /* a new lease hears the state at once */
            s_appMic = mic && TALK_HAS_MIC;
            s_appQuiet = quiet;
            if (!was && !quiet) piezo_voice_stop();   /* the app plays it from here */
        }
        if (mic && !TALK_HAS_MIC) Serial.println("ERR talk app mic: no microphone on this board (it streams what it hears)");
        Serial.printf("OK talk app %ld%s\n", secs, s_appMic ? " mic" : "");
        return true;
    }
    uint8_t ck = 0, to[3];
    if (a == "pttapp" && press_args(b, &on, &ck, to)) {   /* the app's microphone keys an over (`talk up` frames) */
        if (on && !press_conv_ok(ck, to)) return true;
        if (on) {
            s_pressCk = ck;
            memcpy(s_pressTo, to, 3);
        }
        talk_ptt(TALK_BY_APP, on);
        if (on) s_appUpMs = millis();         /* its first frame has 600 ms to come */
        Serial.printf("OK talk pttapp %s\n", on ? "on" : "off");
        return true;
    }
    if (a == "ptt" && press_args(b, &on, &ck, to)) {
#if TALK_HAS_MIC
        if (on && !press_conv_ok(ck, to)) return true;
        if (on) {
            s_pressCk = ck;
            memcpy(s_pressTo, to, 3);
        }
        talk_ptt(TALK_BY_CONSOLE, on);
        Serial.printf("OK talk ptt %s\n", on ? "on" : "off");
#else
        Serial.println("ERR talk ptt: no microphone on this board (talk with the app's: talk pttapp)");
#endif
        return true;
    }
    if (a == "freq") {                        /* talk freq mesh|1-11 */
        long f = b == "mesh" ? 0 : b.toInt();
        if (!b.length() || (b != "mesh" && (f < 1 || f > 11)) || !talk_set_freq((uint8_t)f)) {
            Serial.println(TALK_HAS_C5 ? "ERR usage: talk freq mesh|1-11 (2.4 GHz, the US channels)"
                                       : "ERR talk freq: no C5 here, TALK rides the mesh's channel");
            return true;
        }
        Serial.printf("OK talk freq %s ch %u %u MHz\n", s_freq ? b.c_str() : "mesh", talk_channel(), talk_mhz());
        return true;
    }
    if (a == "chirp" && on_off(b, &on)) {
        talk_set_chirp(on);
        Serial.printf("OK talk chirp %s\n", on ? "on" : "off");
        return true;
    }
#if PIEZO_VOICE
    if (a == "voice" && on_off(b, &on)) {     /* what is heard, out of this board's own beeper (piezo_voice.h) */
        talk_set_voice(on);
        Serial.printf("OK talk voice %s\n", on ? "on" : "off");
        return true;
    }
#endif
#if TALK_OPUS_TX
    if (a == "codec" && (!b.length() || b == "opus" || b == "adpcm")) {   /* this board's own microphone, over the air */
        if (b.length()) {
            s_opus = b == "opus";
            s_slow = 0;
            save();
        }
        Serial.printf("OK talk codec %s%s\n", s_opus ? "opus" : "adpcm", s_opus && !opus_next() ? " (its encoder was too slow: ADPCM for 5 minutes, or till this is set again)" : "");
        return true;
    }
    if (a == "codec" && b.startsWith("time")) {   /* talk codec time [0-10]: the encoder timed, nothing sent */
        String c = b.substring(4);
        c.trim();
        const int x = c.length() ? c.toInt() : -1;
        if (own_over() || !talk_opus_time(x)) Serial.println("ERR talk codec time: not while a voice goes out, or no memory");
        else Serial.println("OK talk codec time: a made-up voice, its numbers in 2.5 s");
        return true;
    }
#endif
    if (a == "echo" && on_off(b, &on)) {
        s_echo = on;
        Serial.printf("OK talk echo %s\n", on ? "on" : "off");
        return true;
    }
    if (a == "zero") {                        /* the measurements from now: the C5's own heard back, capture to queue */
        s_selfN = s_selfSum = s_selfMin = s_selfMax = s_selfOther = 0;
        s_capN = s_capSum = s_capMax = 0;
        meshVoiceAirReset();
        Serial.println("OK talk zero");
        return true;
    }
    if (a == "log" && on_off(b, &on)) {
        s_log = on;
        Serial.printf("OK talk log %s\n", on ? "on" : "off");
        return true;
    }
    if (a == "air") {                         /* talk air <64|128|192|250> [count]: test frames, 25 a second */
        int cls = b.toInt(), cnt = 100;
        int s2 = b.indexOf(' ');
        if (s2 > 0) cnt = b.substring(s2 + 1).toInt();
        if ((cls != 64 && cls != 128 && cls != 192 && cls != 250) || cnt < 1 || cnt > 2000) {
            Serial.println("ERR usage: talk air <64|128|192|250> [count 1..2000]");
            return true;
        }
        s_airBody = cls - 27 - 15;            /* the seal's 27, the mesh's header 12 and the node id 3 */
        s_airLeft = cnt;
        s_airAt = millis();
        meshVoiceAirReset();
        Serial.printf("OK talk air %d %d\n", cls, cnt);
        return true;
    }
    Serial.println("ERR usage: talk [ptt on|off [all|NODEID|gGROUP] | freq mesh|1-11 | chirp on|off | " TALK_VOICE_USE TALK_CODEC_USE "echo on|off | log on|off | "
                   "zero | air <64|128|192|250> [count] | app <s> [quiet] [mic] | pttapp on|off [all|NODEID|gGROUP] | up <base64>]");
    return true;
}
