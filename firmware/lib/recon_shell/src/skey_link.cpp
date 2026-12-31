/**
 * skey_link.cpp - the sound key on a board (skey_link.h): the session, its radio, its sound, the
 * OUI SPY's button, the console's `skey` and the SKEY lines.
 *
 * Contexts. The radio's frames come in the Wi-Fi task and the microphone's reads in its own task:
 * each only copies into a queue (under s_mux), and the loop (skl_tick, every pass) does the rest:
 * the modem, the protocol, the screen's state, the lines.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <math.h>
#include <string.h>

#include "mesh.h"
#include "rb_mesh.h"
#include "rb_led.h"   /* the LED switch's gate: the XIAO's LED */
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "skey_link.h"
#include "skey_modem.h"
#include "skey_proto.h"

#ifdef BOARD_OUISPY_XIAO
#define SKL_MIC 0                /* no microphone: it gives, never takes */
#define SKL_BTN_PIN 0            /* BOOT: the OUI SPY's one button */
#define SKL_LED_PIN 21           /* the XIAO's user LED, low = on (rb_mesh.cpp's LED_PIN) */
#define SKL_HOLD_MS 2000         /* the button held this long: giving starts (or stops) */
#else
#define SKL_MIC 1
#include "mic.h"
#endif

#ifndef BOARD_OUISPY_XIAO
#include "feedback.h"            /* the end's lights and motor (the Recon's; the OUI SPY has its LED) */
#endif

#include "rb_out_redirect.h"     /* last: Serial is the console, so the SKEY lines reach the phone too */

#define RING        8192         /* microphone samples waiting for the loop: 256 ms */
#define RXQ         24           /* radio frames waiting for the loop (a HELLO is 10) */
#define FEED_MAX    4096         /* samples into the modem in one pass at most: 128 ms of sound */
#define MIC_WAIT_MS 1500         /* a giver's microphone this long to come up, else it gives as an OUI SPY */

typedef struct {
    uint8_t len;
    uint8_t d[SKEY_FRAME_MAX];
} skl_frame_t;

static skey_giver_t *s_g;
static skey_taker_t *s_t;
static skey_rx_t *s_rx;
static int16_t *s_ring;
static skl_frame_t *s_q;
static volatile uint32_t s_ringW, s_ringR, s_qW, s_qR;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static bool s_on;                /* a session running */
static bool s_pend;              /* giving: the first beep waits for the microphone */
static uint32_t s_pendAt;
static skl_status_t s_st;
static skey_io_t s_io;

/* the radio as the session found it */
static bool s_lent, s_own, s_wifiWas, s_joining;
static wifi_mode_t s_wifiMode;

/* for `skey stats` */
static uint32_t s_tx, s_txFail, s_rxN, s_rxDrop, s_beeps, s_beepsLost, s_heardN, s_lostSamples, s_stepUs;
static float s_heardDb = -140.0f;

/* ------------------------------------------------------------------ memory */
static void *big(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_calloc(1, n, MALLOC_CAP_8BIT);
}

/* Wiped (stores the compiler keeps) and given back. */
static void drop(void *p, size_t n)
{
    if (!p) return;
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
    heap_caps_free(p);
}

/* ------------------------------------------------------------------- radio */
/* The Wi-Fi task: a frame of this protocol into the queue (taken, even when it has no room). */
static bool on_frame(const uint8_t *d, int len)
{
    if (!skey_is_frame(d, len)) return false;
    if (len > SKEY_FRAME_MAX) return true;
    portENTER_CRITICAL(&s_mux);
    if (s_q && s_qW - s_qR < RXQ) {
        skl_frame_t *f = &s_q[s_qW % RXQ];
        f->len = (uint8_t)len;
        memcpy(f->d, d, (size_t)len);
        s_qW++;
    } else {
        s_rxDrop++;
    }
    portEXIT_CRITICAL(&s_mux);
    return true;
}

#if ESP_IDF_VERSION_MAJOR >= 5
static void own_recv(const esp_now_recv_info_t *, const uint8_t *d, int len) { on_frame(d, len); }
#else
static void own_recv(const uint8_t *, const uint8_t *d, int len) { on_frame(d, len); }
#endif

static void io_send(void *, const uint8_t *frame, int len)
{
    static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    if (esp_now_send(bc, frame, (size_t)len) == ESP_OK) s_tx++;
    else s_txFail++;
}

static void io_beep(void *, const uint8_t payload[SKEY_PAYLOAD])
{
    uint8_t tones[SKEY_SYMS];
    uint16_t hz[SKEY_SYMS];
    skey_encode(payload, tones);
    for (int i = 0; i < SKEY_SYMS; ++i) hz[i] = (uint16_t)lroundf(skey_tone_hz(tones[i]));
    if (shell_tones(hz, SKEY_SYMS, SKEY_SYM_MS)) s_beeps++;
    else s_beepsLost++;   /* (a beep still playing: the protocol beeps again later) */
}

static void io_tune(void *, int ch)
{
    if (ch < 1 || ch > 14) return;
    esp_wifi_set_channel((uint8_t)ch, WIFI_SECOND_CHAN_NONE);
    s_st.channel = (uint8_t)ch;
}

/* The radio for the session: lent by the mesh, ESP-NOW (the mesh's, or one of its own), on ch (0: as
 * it is). NULL, or why not. */
static const char *radio_up(int ch)
{
    if (!rbmesh_radio_borrow_key()) {
        if (rbmesh_radio_lent()) return "THE RADIO IS ON WI-FI FOR A MOMENT (MAP, UPDATE, FAA): TRY AGAIN";
        if (rbmesh_state() == RBM_PAUSED) return "THE RUNNING MODE HAS THE RADIO: SWITCH IT OFF FIRST";
        return "THE RADIO IS BUSY: A PHONE IS ON THE MODE'S WI-FI";
    }
    s_lent = true;
    wifi_mode_t m = WIFI_MODE_NULL;
    s_wifiWas = esp_wifi_get_mode(&m) == ESP_OK;
    s_wifiMode = m;
    if (!s_wifiWas) {
        WiFi.persistent(false);
        WiFi.mode(WIFI_STA);
    } else if (m == WIFI_MODE_NULL) {
        esp_wifi_set_mode(WIFI_MODE_STA);
    } else if (m == WIFI_MODE_AP) {
        esp_wifi_set_mode(WIFI_MODE_APSTA);   /* ESP-NOW rides the STA side; the AP stays */
    }
    if (rbmesh_state() == RBM_UP) {
        meshSetRawRx(on_frame);               /* the mesh's ESP-NOW: its broadcast peer, its rate */
    } else {
        if (esp_now_init() != ESP_OK) return "THE RADIO WOULD NOT START";
        s_own = true;
        /* the mesh's Long Range settings (mesh.cpp mesh_init): both ends must have them */
        esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
#ifdef MESH_ESPNOW_LR_RATE
        esp_wifi_config_espnow_rate(WIFI_IF_STA, (wifi_phy_rate_t)MESH_ESPNOW_LR_RATE);
#endif
        esp_now_register_recv_cb(own_recv);
        esp_now_peer_info_t peer;
        memset(&peer, 0, sizeof peer);
        memset(peer.peer_addr, 0xff, 6);
        peer.channel = 0;                     /* the channel the radio is on */
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = false;
        if (esp_now_add_peer(&peer) != ESP_OK) return "THE RADIO WOULD NOT START";
    }
    if (ch >= 1 && ch <= 14) io_tune(NULL, ch);
    return NULL;
}

static void radio_down(void)
{
    meshSetRawRx(nullptr);
    /* the last frames (an ABORT) out of the driver's queue on the session's channel, before the
     * mesh's return parks the radio on its own (or ESP-NOW goes) */
    if (s_lent) delay(30);
    if (s_own) {
        esp_now_unregister_recv_cb();
        esp_now_deinit();
        s_own = false;
    }
    /* Wi-Fi as it was (a key taken: the mesh starts on it from here) */
    if (s_lent && !s_joining) {
        if (!s_wifiWas) WiFi.mode(WIFI_OFF);
        else if (s_wifiMode == WIFI_MODE_NULL) esp_wifi_set_mode(WIFI_MODE_NULL);
    }
    if (s_lent) {
        rbmesh_radio_return_key();            /* (an AP-only mode gets its AP back, a sniffer its channel) */
        s_lent = false;
    }
}

/* -------------------------------------------------------------- microphone */
#if SKL_MIC
/* The microphone's task: a read into the ring for the loop. The loop fell behind: the read is lost. */
static void on_samples(const int16_t *pcm, int n, uint32_t rate)
{
    if (rate != SKEY_RATE || n <= 0) return;
    portENTER_CRITICAL(&s_mux);
    if (s_ring) {
        uint32_t w = s_ringW;
        if (w - s_ringR + (uint32_t)n > RING) {
            s_lostSamples += (uint32_t)n;
        } else {
            uint32_t at = w % RING, first = (uint32_t)n < RING - at ? (uint32_t)n : RING - at;
            memcpy(s_ring + at, pcm, first * sizeof(int16_t));
            if ((uint32_t)n > first) memcpy(s_ring, pcm + first, ((uint32_t)n - first) * sizeof(int16_t));
            s_ringW = w + (uint32_t)n;
        }
    }
    portEXIT_CRITICAL(&s_mux);
}

static void heard(const skey_frame_t *f, uint32_t now)
{
    s_heardN++;
    s_heardDb = f->level_db;
    if (s_g) skey_give_heard(s_g, f->payload, f->level_db, now);
    if (s_t) skey_take_heard(s_t, f->payload, f->level_db, now);
}

/* What the microphone brought since the last pass, through the modem. */
static void hear(uint32_t now)
{
    if (!s_rx) return;
    uint32_t fed = 0;
    while (fed < FEED_MAX) {
        uint32_t w, r;
        portENTER_CRITICAL(&s_mux);
        w = s_ringW;
        r = s_ringR;
        portEXIT_CRITICAL(&s_mux);
        if (w == r) break;
        uint32_t at = r % RING, n = w - r;
        if (n > RING - at) n = RING - at;     /* up to the ring's end, the rest next time round */
        if (n > 1024) n = 1024;
        skey_frame_t fr[2];
        int k = skey_rx_feed(s_rx, s_ring + at, (int)n, fr, 2);
        portENTER_CRITICAL(&s_mux);
        s_ringR = r + n;
        portEXIT_CRITICAL(&s_mux);
        fed += n;
        for (int i = 0; i < k; ++i) heard(&fr[i], now);
    }
}

static void mic_on(bool on)
{
    if (on) {
        mic_set_key_tap(on_samples);
        mic_want(MIC_BY_KEY, true);
    } else {
        mic_want(MIC_BY_KEY, false);
        mic_set_key_tap(nullptr);
    }
}
#endif

/* ---------------------------------------------------------------- the LED */
#ifdef BOARD_OUISPY_XIAO
static int8_t s_led = -1;
static void led(bool on)
{
    if (s_led == (int8_t)on) return;
    s_led = (int8_t)on;
    pinMode(SKL_LED_PIN, OUTPUT);
    rb_led_pin_write(on ? LOW : HIGH);   /* lit only with the LED switch on (rb_led.h) */
}
#endif

/* ------------------------------------------------------------------ state */
static const char *const k_phase[] = { "idle",   "beep",  "check", "press", "send", "listen",
                                       "heard",  "check", "press", "key",   "ask",  "done" };

static const char *end_name(int e)
{
    if (e == SKL_E_MIC) return "the microphone stopped";
    return skey_end_name(e);
}

void skl_status(skl_status_t *out)
{
    *out = s_st;
    uint32_t now = millis(), left = 0;
#if SKL_MIC
    out->level = s_on && mic_state() == MIC_RUN ? mic_level_db() : -140.0f;
#else
    out->level = -140.0f;
#endif
    if (s_on && s_t && s_t->state == SKEY_T_ASK) {
        uint32_t gone = now - s_t->askAt;
        left = gone < SKEY_ASK_MS ? SKEY_ASK_MS - gone : 0;
    } else if (s_on && (s_t || (s_g && !s_pend))) {
        uint32_t gone = now - (s_t ? s_t->t0 : s_g->t0);
        left = gone < SKEY_SESSION_MS ? SKEY_SESSION_MS - gone : 0;
    } else if (s_on) {
        left = SKEY_SESSION_MS;
    }
    out->leftS = (left + 999) / 1000;
}

bool skl_running(void) { return s_on; }

static void announce(void)
{
    skl_status_t st;
    skl_status(&st);
    Serial.printf("SKEY {\"role\":\"%s\",\"st\":\"%s\",\"end\":\"%s\",\"fp\":\"%s\",\"have\":\"%s\",\"heard\":%d,"
                  "\"gbtn\":%d,\"hears\":%d,\"ch\":%u,\"mch\":%u,\"left\":%u,\"joined\":%d}\n",
                  st.phase == SKL_NONE ? "" : st.give ? "give" : "take", k_phase[st.phase],
                  st.phase == SKL_DONE ? end_name(st.end) : "", st.fp, st.haveFp, st.heard ? 1 : 0,
                  st.heard && !st.giverRecon ? 1 : 0, st.hears ? 1 : 0, (unsigned)st.channel, (unsigned)st.meshCh,
                  (unsigned)st.leftS, st.joined ? 1 : 0);
}

static uint8_t phase_now(uint32_t now)
{
    if (s_g) {
        if (s_pend) return SKL_G_BEEP;
        switch (s_g->state) {
            case SKEY_G_OFFER: return SKL_G_BEEP;
            case SKEY_G_CONF: return !s_g->hears && skey_give_ready(s_g, now) ? SKL_G_PRESS : SKL_G_CHECK;
            case SKEY_G_KEY: return SKL_G_SEND;
            default: return SKL_DONE;
        }
    }
    if (s_t) {
        switch (s_t->state) {
            case SKEY_T_LISTEN: return SKL_T_LISTEN;
            case SKEY_T_OFFER: return SKL_T_HEARD;
            case SKEY_T_HELLO: return SKL_T_CHECK;
            case SKEY_T_KEY: return skey_take_press(s_t) ? SKL_T_PRESS : SKL_T_KEY;
            case SKEY_T_ASK: return SKL_T_ASK;
            default: return SKL_DONE;
        }
    }
    return s_st.phase;
}

/* The session's state into s_st; a SKEY line when it changed. */
static void update(uint32_t now)
{
    bool changed = false;
    uint8_t ph = phase_now(now);
    if (ph != s_st.phase) {
        s_st.phase = ph;
        changed = true;
    }
    if (s_t) {
        if (s_t->heard && !s_st.heard) {
            s_st.heard = true;
            s_st.giverRecon = s_t->giverHears;
            changed = true;
        }
        if (s_t->state == SKEY_T_ASK && !s_st.fp[0]) {
            memcpy(s_st.fp, s_t->fp, sizeof s_st.fp);
            s_st.meshCh = (uint8_t)s_t->meshCh;
            changed = true;
        }
    }
    if (changed) {
        s_st.seq++;
        announce();
    }
}

/* -------------------------------------------------------------- a session */
static void teardown(void)
{
    s_on = false;
    s_pend = false;
    shell_tones_stop();                       /* a frame still sounding stops with the session */
#if SKL_MIC
    mic_on(false);
#endif
    radio_down();
    portENTER_CRITICAL(&s_mux);
    int16_t *ring = s_ring;
    skl_frame_t *q = s_q;
    s_ring = nullptr;
    s_q = nullptr;
    portEXIT_CRITICAL(&s_mux);
    drop(ring, RING * sizeof(int16_t));
    drop(q, RXQ * sizeof(skl_frame_t));
    drop(s_rx, sizeof *s_rx);
    drop(s_g, sizeof *s_g);
    drop(s_t, sizeof *s_t);
    s_rx = nullptr;
    s_g = nullptr;
    s_t = nullptr;
#ifdef BOARD_OUISPY_XIAO
    led(false);
#endif
}

/* The end heard and felt: a key given or taken, four rising notes with both lights green and the
 * motor's taps in step; a session that failed, the low tone with both lights red and one long buzz. */
static void celebrate(bool ok)
{
    if (ok) shell_chime_key();
    else shell_beep(RB_NOTICE(2000, 500), 250);   /* low, yet in the Recon piezo's reach (rb_buzz.h) */
#ifndef BOARD_OUISPY_XIAO
    feedback_key(ok);
#endif
}

/* Over: how, the session let go, a sound, a line. */
static void finish(int end)
{
    s_st.end = (uint8_t)end;
    s_st.phase = SKL_DONE;
    teardown();
    if (end == SKEY_E_GIVEN || end == SKEY_E_TAKEN) celebrate(true);
    else if (end != SKEY_E_STOPPED && end != SKEY_E_DECLINED) celebrate(false);
    s_st.seq++;
    announce();
}

/* Everything a session holds, and its radio; NULL, or why not. */
static const char *setup(bool give)
{
    uint32_t seq = s_st.seq + 1;
    memset(&s_st, 0, sizeof s_st);
    s_st.seq = seq;
    s_st.give = give;
    s_tx = s_txFail = s_rxN = s_rxDrop = s_beeps = s_beepsLost = s_heardN = s_lostSamples = s_stepUs = 0;
    s_heardDb = -140.0f;
    s_qW = s_qR = s_ringW = s_ringR = 0;
    skl_frame_t *q = (skl_frame_t *)big(RXQ * sizeof(skl_frame_t));
    if (give) s_g = (skey_giver_t *)big(sizeof *s_g);
    else s_t = (skey_taker_t *)big(sizeof *s_t);
    bool ok = q && (s_g || s_t);
#if SKL_MIC
    s_rx = (skey_rx_t *)big(sizeof *s_rx);
    int16_t *ring = (int16_t *)big(RING * sizeof(int16_t));
    ok = ok && s_rx && ring;
    portENTER_CRITICAL(&s_mux);
    s_ring = ring;
    s_q = q;
    portEXIT_CRITICAL(&s_mux);
    if (s_rx) skey_rx_init(s_rx);
#else
    portENTER_CRITICAL(&s_mux);
    s_q = q;
    portEXIT_CRITICAL(&s_mux);
#endif
    if (!ok) {
        teardown();
        return "NO MEMORY FOR IT NOW";
    }
    int ch = give ? rbmesh_channel() : 0;
    const char *why = radio_up(ch);
    if (why) {
        teardown();
        return why;
    }
    s_io.ctx = NULL;
    s_io.send = io_send;
    s_io.beep = io_beep;
    s_io.tune = io_tune;
    uint32_t now = millis();
    s_on = true;
    if (give) {
        rbmesh_key_fp(s_st.fp);
#if SKL_MIC
        mic_on(true);
        s_pend = true;                        /* the first beep once the microphone runs: it says whether this board hears */
        s_pendAt = now;
#else
        if (!skey_give_start(s_g, &s_io, meshCfg.key, rbmesh_channel(), ch, false, now)) {
            teardown();
            return "THIS KEY CANNOT GO BY SOUND (8-63 PLAIN CHARACTERS)";
        }
#endif
    } else {
        if (rbmesh_key_set()) rbmesh_key_fp(s_st.haveFp);
#if SKL_MIC
        mic_on(true);
#endif
        skey_take_start(s_t, &s_io, now);
    }
    s_st.phase = phase_now(now);
    announce();
    return NULL;
}

bool skl_give(const char **why)
{
    const char *w = NULL;
    skl_stop();
    if (!rbmesh_key_set()) w = "NO FLEET KEY TO GIVE";
    /* the key goes by the buzzer's tones, and a muted buzzer plays none (rb_buzz.h): the taker would
       listen for nothing */
    else if (!rbmesh_buzzer_on()) w = "THE BUZZER IS MUTED: TURN IT ON TO GIVE THE KEY BY SOUND";
    else w = setup(true);
    if (why) *why = w;
    return !w;
}

bool skl_take(const char **why)
{
    const char *w = NULL;
    skl_stop();
#if SKL_MIC
    if (mic_state() == MIC_RUN && mic_rate() != SKEY_RATE) w = "THE MICROPHONE RUNS AT ANOTHER RATE (MIC RATE 32000)";
    else w = setup(false);
#else
    w = "NO MICROPHONE ON THIS BOARD: IT CAN ONLY GIVE";
#endif
    if (why) *why = w;
    return !w;
}

void skl_stop(void)
{
    if (s_on) {
        if (s_g) skey_give_stop(s_g);         /* a taker that was answered hears it is over */
        if (s_t) skey_take_stop(s_t);
        teardown();
    }
    bool was = s_st.phase != SKL_NONE;
    uint32_t seq = s_st.seq + 1;
    memset(&s_st, 0, sizeof s_st);
    s_st.seq = seq;
    if (was) announce();
}

bool skl_accept(const char **why)
{
    if (!s_on || !s_t || s_t->state != SKEY_T_ASK) {
        if (why) *why = "NO KEY IS WAITING";
        return false;
    }
    char key[SKEY_KEY_PT - 2];
    int ch = 0;
    if (!skey_take_accept(s_t, key, &ch)) {
        if (why) *why = "THE KEY COULD NOT BE TAKEN";
        finish(SKEY_E_BAD_KEY);
        return false;
    }
    /* the session let go first (the radio back with the mesh, Wi-Fi left up for it), then the key and
     * the fleet's channel set, and the mesh on them */
    s_st.end = SKEY_E_TAKEN;
    s_st.phase = SKL_DONE;
    s_joining = true;
    teardown();
    s_joining = false;
    bool ok = rbmesh_join(key, (uint8_t)ch);
    volatile char *v = key;
    for (size_t i = 0; i < sizeof key; ++i) v[i] = 0;
    s_st.joined = ok;
    if (ok) rbmesh_key_fp(s_st.haveFp);
    else s_st.end = SKEY_E_BAD_KEY;
    celebrate(ok);
    s_st.seq++;
    announce();
    if (!ok && why) *why = "THE KEY WAS REFUSED";
    return ok;
}

void skl_decline(void)
{
    if (!s_on || !s_t || s_t->state != SKEY_T_ASK) return;
    skey_take_decline(s_t);
    finish(SKEY_E_DECLINED);
}

bool skl_press(void)
{
    if (!s_on || !s_g || s_pend) return false;
    uint32_t now = millis();
    if (s_g->hears || !skey_give_ready(s_g, now)) return false;
    skey_give_button(s_g, now);
    return true;
}

/* ---------------------------------------------------------- the OUI SPY */
#ifdef BOARD_OUISPY_XIAO
/* BOOT: held 2 s, giving starts (or a session running stops); pressed while giving, the key goes once
 * the taker's screen says so (the LED on). */
static void button_tick(uint32_t now)
{
    static bool init, down, held;
    static uint32_t downAt, changedAt;
    if (!init) {
        pinMode(SKL_BTN_PIN, INPUT_PULLUP);
        init = true;
        return;
    }
    bool d = digitalRead(SKL_BTN_PIN) == LOW;
    if (d != down && now - changedAt >= 30) {
        changedAt = now;
        down = d;
        if (d) {
            downAt = now;
            held = false;
        } else if (!held && s_on && s_g) {
            if (skl_press()) shell_beep(2400, 60);
            else shell_beep(600, 80);         /* not yet: the taker's screen says when */
        }
    }
    if (down && !held && now - downAt >= SKL_HOLD_MS) {
        held = true;
        if (s_on) {
            skl_stop();
            shell_beep(700, 150);
        } else {
            const char *why = NULL;
            if (!skl_give(&why)) {
                shell_beep(400, 400);
                Serial.printf("[SKEY] not giving: %s\n", why ? why : "?");
            }
        }
    }
    /* the LED: steady while the button sends the key, a blink a second while giving */
    if (s_on && s_g && !s_pend) led(skey_give_ready(s_g, now) || (now % 1000) < 80);
    else led(false);
}
#endif

/* ------------------------------------------------------------------ the loop */
void skl_tick(void)
{
    uint32_t now = millis();
#ifdef BOARD_OUISPY_XIAO
    button_tick(now);
#endif
    if (!s_on) return;
    uint32_t t0 = micros();
    for (int k = 0; k < RXQ; ++k) {
        skl_frame_t f;
        bool got = false;
        portENTER_CRITICAL(&s_mux);
        if (s_q && s_qR != s_qW) {
            f = s_q[s_qR % RXQ];
            s_qR++;
            got = true;
        }
        portEXIT_CRITICAL(&s_mux);
        if (!got) break;
        s_rxN++;
        if (s_g) skey_give_radio(s_g, f.d, f.len, 0, now);
        if (s_t) skey_take_radio(s_t, f.d, f.len, 0, now);
    }
#if SKL_MIC
    hear(now);
    mic_state_t ms = mic_state();
    if (s_t && (ms == MIC_FAIL || (ms == MIC_RUN && mic_rate() != SKEY_RATE))) {
        skey_take_stop(s_t);
        finish(SKL_E_MIC);
        return;
    }
    if (s_pend) {
        bool run = ms == MIC_RUN && mic_rate() == SKEY_RATE;
        if (run || ms == MIC_FAIL || now - s_pendAt >= MIC_WAIT_MS) {
            s_pend = false;
            s_st.hears = run;
            if (!run) mic_on(false);          /* no use for it: the taker's screen will say to press SEND here */
            if (!skey_give_start(s_g, &s_io, meshCfg.key, rbmesh_channel(), s_st.channel, run, now)) {
                finish(SKEY_E_BAD_KEY);
                return;
            }
            s_st.seq++;
            announce();
        }
    }
#endif
    if (s_g && !s_pend) skey_give_tick(s_g, now);
    if (s_t) skey_take_tick(s_t, now);
    uint32_t us = micros() - t0;
    if (us > s_stepUs) s_stepUs = us;
    if (s_g && s_g->state == SKEY_G_DONE) {
        finish(s_g->end);
        return;
    }
    if (s_t && s_t->state == SKEY_T_DONE) {
        finish(s_t->end);
        return;
    }
    update(now);
}

/* ---------------------------------------------------------------- console */
static void say_why(const char *why)
{
    char w[96];
    size_t i = 0;
    for (; why && why[i] && i + 1 < sizeof w; ++i) w[i] = (char)tolower((unsigned char)why[i]);
    w[i] = 0;
    Serial.printf("ERR skey: %s\n", w);
}

bool skey_console(const String &verb, const String &rest)
{
    if (verb != "skey") return false;
    String a = rest;
    a.trim();
    a.toLowerCase();
    const char *why = NULL;
    if (a.length() == 0 || a == "status") {
        announce();
    } else if (a == "give") {
#if SKL_MIC
        skey_open();   /* the Recon's own screen first: the key's fingerprint shows there too */
#endif
        if (skl_give(&why)) Serial.println("OK skey give: beeping; hold the Recon that takes it next to this board");
        else say_why(why);
    } else if (a == "take") {
#if SKL_MIC
        skey_open();
#endif
        if (skl_take(&why)) Serial.println("OK skey take: listening; start giving on the other board");
        else say_why(why);
    } else if (a == "stop") {
        skl_stop();
        Serial.println("OK skey stop");
    } else if (a == "go") {
        if (skl_press()) Serial.println("OK skey go: the key is going");
        else Serial.println("ERR skey: not now: the key goes once the taker's screen says to press the button");
    } else if (a == "accept") {
        if (skl_accept(&why)) Serial.println("OK skey accept: the key is set, the mesh joins its channel");
        else say_why(why);
    } else if (a == "decline") {
        bool asked = s_on && s_t && s_t->state == SKEY_T_ASK;
        skl_decline();
        if (asked) Serial.println("OK skey decline");
        else Serial.println("ERR skey: no key is waiting");
    } else if (a == "stats") {
        Serial.printf("OK skey stats: frames out %lu (refused %lu), in %lu (dropped %lu), beeps %lu (lost %lu), "
                      "heard %lu (last %.1f dBFS), samples lost %lu, longest step %lu us\n",
                      (unsigned long)s_tx, (unsigned long)s_txFail, (unsigned long)s_rxN, (unsigned long)s_rxDrop,
                      (unsigned long)s_beeps, (unsigned long)s_beepsLost, (unsigned long)s_heardN, s_heardDb,
                      (unsigned long)s_lostSamples, (unsigned long)s_stepUs);
    } else {
        Serial.println("ERR usage: skey [give|take|stop|go|accept|decline|stats] (the fleet key by sound)");
    }
    return true;
}
