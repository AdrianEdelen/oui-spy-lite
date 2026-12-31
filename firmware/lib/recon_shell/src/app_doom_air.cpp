/**
 * app_doom_air.cpp - the air between Recons that play DOOM with each other (app_doom_air.h).
 *
 * What was heard waits in a ring, from the loop to the game's task. A match of four is 105 packets a second to each of
 * them, and the loop is up to 70 ms at a picture: 8 at most come at once, the ring has room for 32.
 */
#if defined(RB_DOOM) && RB_DOOM

#include "app_doom_air.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <stdlib.h>
#include <string.h>

#include "app_siggen.h"
#include "c5_coscan.h"
#include "doom_port.h"
#include "link_proto.h"
#include "mesh.h"
#include "ms_time.h"
#include "shell.h"

#include "rb_out_redirect.h"

#define RING     32
#define ASK_MS   1000                /* the C5 goes back to its scan after 3 s without a word (link_proto.h) */
#define FRESH_MS 1500                /* it says how it stands twice a second */
#define LEASE_MS 5000                /* the game's task has said nothing for so long: the C5 is let go */
#define BUSY_MS  8000                /* the C5 asked for so long and not there: something else has it */

struct doom_air {
    /* the game's task says, */
    volatile bool want;
    volatile uint32_t wantAt;
    bool key;
    uint32_t keyAt;                  /* tried then (0 never) */
    volatile uint32_t sent, opened, shut;         /* ... counted since the last `doom air`; shut: not to be opened */
    volatile int8_t rssi;
    /* the loop says */
    volatile uint8_t how;
    uint8_t ch;
    uint32_t askAt, missAt;          /* asked for the C5; since when it is not there */
    link_talk_state_t c5;            /* what it said last, */
    uint32_t c5At;                   /* ... then (0 nothing yet) */
    uint32_t heard, full;
    /* from the loop to the game's task: put, got count on */
    uint8_t put, got;
    struct { int8_t rssi; uint8_t n, b[MESH_DOOM_MOST]; } ring[RING];
};

static doom_air_t *s_air;            /* the loop's: this opening's */
static bool s_has;                   /* the C5 is asked for it */

/* ------------------------------------------------------------------ the game's task */

int doom_air_want(doom_air_t *a, bool on)
{
    const uint32_t now = millis();
    if (!on) {
        a->want = false;
        if (a->key) meshDoomKey(false);
        a->key = false;
        a->keyAt = 0;
        return DOOM_AIR_OFF;
    }
    if (!a->key && (!a->keyAt || now - a->keyAt >= ASK_MS)) {        /* (set while the page is up: from then on) */
        a->keyAt = now ? now : 1;
        a->key = meshDoomKey(true);
    }
    if (!a->key) {
        a->want = false;
        return DOOM_AIR_NOKEY;
    }
    a->wantAt = now;
    a->want = true;
    return a->how == DOOM_AIR_OFF ? DOOM_AIR_WAITS : a->how;
}

/* (Through this stack: the engine's memory is no place for the DMA that the cipher's unit works by.) */
void doom_air_send(doom_air_t *a, const void *p, int n)
{
    uint8_t in[MESH_DOOM_MOST], out[MESH_DOOM_MOST];
    if (!a->key || n <= 0 || n > (int)sizeof in - MESH_DOOM_MORE) return;
    memcpy(in, p, (size_t)n);
    n = meshDoomSeal(in, n, out);
    if (!n) return;
    shell_link_send(LINK_T_TALK, LINK_TALK_TX, 0, out, n);
    a->sent++;
}

int doom_air_recv(doom_air_t *a, void *p, int cap)
{
    uint8_t in[MESH_DOOM_MOST], out[MESH_DOOM_MOST];
    a->wantAt = millis();                        /* (a level that loads reads the air, and no more than that) */
    if (a->got == __atomic_load_n(&a->put, __ATOMIC_ACQUIRE)) return 0;
    const auto &r = a->ring[a->got % RING];
    const int n = r.n;
    const int8_t rssi = r.rssi;
    memcpy(in, r.b, (size_t)n);
    __atomic_store_n(&a->got, (uint8_t)(a->got + 1), __ATOMIC_RELEASE);
    const int k = a->key ? meshDoomOpen(in, n, out) : 0;
    if (!k || k > cap) {
        a->shut++;
        return -1;
    }
    memcpy(p, out, (size_t)k);
    a->rssi = rssi;
    a->opened++;
    return k;
}

/* ------------------------------------------------------------------ the loop */

doom_air_t *doom_air_start(void)
{
    doom_air_t *a = (doom_air_t *)heap_caps_calloc(1, sizeof *a, MALLOC_CAP_SPIRAM);
    if (a) a->ch = DOOM_AIR_CH;
    s_air = a;
    return a;
}

static void let_go(void)
{
    if (!s_has) return;
    shell_link_send(LINK_T_TALK, LINK_TALK_OFF, 0, NULL, 0);
    s_has = false;
    coscan_batt_quiet();                         /* (a transmitter's load off, as TALK says it) */
}

void doom_air_free(doom_air_t *a)
{
    if (!a) return;
    if (a->key) meshDoomKey(false);              /* (its task is over) */
    if (s_air == a) let_go(), s_air = nullptr;
    heap_caps_free(a);
}

bool doom_air_has(void) { return s_has; }

void doom_air_tick(uint32_t now)
{
    doom_air_t *const a = s_air;
    if (!a || !a->want || ms_since(now, a->wantAt, 1000) >= LEASE_MS) {
        let_go();
        if (a) a->how = DOOM_AIR_OFF;
        return;
    }
    if (!s_has) a->missAt = now, coscan_batt_quiet();
    if (!s_has || now - a->askAt >= ASK_MS) {
        const link_talk_on_t on = { LINK_TALK_F_RX };
        shell_link_send(LINK_T_TALK, LINK_TALK_ON, a->ch, (const uint8_t *)&on, (int)sizeof on);
        a->askAt = now;
        s_has = true;
    }
    if (a->c5At && now - a->c5At < FRESH_MS && a->c5.on && !a->c5.err && a->c5.ch == a->ch) {
        a->missAt = now;
        a->how = DOOM_AIR_ON;
        return;
    }
    const int runs = coscan_c5_image();
    const bool busy = runs == COSCAN_IMG_VRX || runs == COSCAN_IMG_SDR || siggen_c5_wanted() || shell_link_diverted();
    a->how = busy || now - a->missAt >= BUSY_MS ? DOOM_AIR_BUSY : DOOM_AIR_WAITS;
}

bool doom_air_link(uint8_t what, uint8_t ch, const uint8_t *p, int len)
{
    doom_air_t *const a = s_air;
    (void)ch;
    if (!a) return false;
    if (what == LINK_TALK_STATE && len >= 4) {
        const uint32_t now = millis();
        memset(&a->c5, 0, sizeof a->c5);         /* (an older C5's is shorter) */
        memcpy(&a->c5, p, (size_t)len < sizeof a->c5 ? (size_t)len : sizeof a->c5);
        a->c5At = now ? now : 1;
        return false;
    }
    if (what != LINK_TALK_RX || !s_has || !meshDoomIs(p + 1, len - 1) || len - 1 > MESH_DOOM_MOST) return false;
    a->heard++;
    if ((uint8_t)(a->put - __atomic_load_n(&a->got, __ATOMIC_ACQUIRE)) >= RING) {
        a->full++;                               /* (the next one says it all again) */
        return true;
    }
    auto &r = a->ring[a->put % RING];
    r.rssi = (int8_t)p[0];
    r.n = (uint8_t)(len - 1);
    memcpy(r.b, p + 1, r.n);
    __atomic_store_n(&a->put, (uint8_t)(a->put + 1), __ATOMIC_RELEASE);
    return true;
}

/* ------------------------------------------------------------------ the console */

bool doom_air_console(const char *t)
{
    static const char *const k[] = { "off", "waits", "on", "no fleet key", "busy" };
    doom_air_t *const a = s_air;
    char *end;
    const long ch = strtol(t, &end, 10);
    if (end != t && (*end || ch < 1 || ch > 11)) return false;
    if (end == t && *t && strspn(t, " ") != strlen(t)) return false;
    if (!a) {
        Serial.println("DOOM AIR {\"state\":\"closed\"}");
        return true;
    }
    if (end != t && ch != a->ch) {
        a->ch = (uint8_t)ch;
        a->askAt = millis() - ASK_MS;            /* (there at the loop's next pass) */
    }
    const link_talk_state_t &c = a->c5;
    Serial.printf("DOOM AIR {\"state\":\"%s\",\"ch\":%u,\"sent\":%lu,\"heard\":%lu,\"opened\":%lu,\"shut\":%lu,\"full\":%lu,\"rssi\":%d,"
                  "\"c5\":{\"age\":%ld,\"on\":%u,\"ch\":%u,\"err\":%u,\"lr\":%u,\"tx\":%lu,\"txfail\":%lu,\"rx\":%lu,\"rxdrop\":%lu,"
                  "\"air_us\":%u,\"air_max_us\":%u}}\n",
                  !a->want && a->keyAt ? k[DOOM_AIR_NOKEY] : k[a->how], a->ch, (unsigned long)a->sent, (unsigned long)a->heard,
                  (unsigned long)a->opened, (unsigned long)a->shut, (unsigned long)a->full, a->rssi,
                  a->c5At ? (long)(millis() - a->c5At) : -1L, c.on, c.ch, c.err, c.lr, (unsigned long)c.tx, (unsigned long)c.txfail,
                  (unsigned long)c.rx, (unsigned long)c.rxdrop, c.air_us, c.air_max_us);
    a->sent = a->heard = a->opened = a->shut = a->full = 0;
    return true;
}

#endif /* RB_DOOM */
