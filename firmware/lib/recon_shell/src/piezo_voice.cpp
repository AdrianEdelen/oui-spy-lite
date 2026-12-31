/**
 * piezo_voice.cpp - a voice heard over TALK out of the Recon's own beeper (piezo_voice.h): its task, the port, what
 * it takes and gives back, and the bench's `voice`.
 *
 * The pin is on or off, 3.07 million bits a second: I2S_NUM_1's data line, no clock and no second pin used. Six blocks
 * of 4 ms are on their way to it, so the task may be 20 ms late before it is heard (a flash write that holds both
 * cores longer plays the last 24 ms again).
 */
#include "piezo_voice.h"

#if PIEZO_VOICE

#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <mbedtls/base64.h>
#include <soc/i2s_periph.h>
#include <string.h>

#include "fox_hunt.h"
#include "mic.h"
#include "ms_time.h"
#include "opus_dec.h"          /* lib/opus_dec: what the apps' voices are read with */
#include "piezo_voice_core.h"
#include "rb_buzz.h"
#include "shell.h"
#include "talk.h"

#include "rb_out_redirect.h"   /* last: `voice` answers the phone too */

static_assert((int)PVC_MUTED == (int)RB_BUZZ_MUTED && (int)PVC_NOTICE == (int)RB_BUZZ_OWN && (int)PVC_FREE == (int)RB_BUZZ_FREE,
              "the core's words for the beeper are rb_buzz.h's");

#define PORT      I2S_NUM_1          /* (the microphone's is I2S_NUM_0) */
#define STACK     6144               /* (Opus's deepest is 2.2 KB of it) */
#define PRIO      5                  /* above the loop and the touch, below the radios */
#define RING      32                 /* frames from the loop to the task: 1.28 s */
#define TAKES     (PVC_WAY * PVC_WORDS * 4 + STACK + 1024)   /* internal RAM: the port's buffers, the stack, the rest */
#define LEFT      (44 * 1024)        /* ... and what stays for the radios */
#define WAITS     300                /* ms: with less than that it is asked for again, this long */
#define AGAIN     2000               /* ms: a voice that could not play is not tried again before this */
#define LATE_US   (PVC_WAY * PVC_BLOCK_US)   /* from one block handed over to the next: all that was under way is out */

#define LOAD(x)     __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)

/* What a voice takes in PSRAM, while it plays. */
typedef struct {
    pvc_frame_t ring[RING];          /* the loop writes, the task reads */
    uint32_t w, r;
    uint32_t want;                   /* the loop: it waits for internal RAM since then (0: not) */
    int end;                         /* the loop: this over is done (its number; -1 none) */
    bool cut;                        /* the loop: quiet */
    bool gone;                       /* the task: it has left, the port and the pin given back */
    bool failed;                     /* ... without a word: no port, no room for its buffers */
    int over;                        /* the task: the over it says, -1 none */
    void *opus;                      /* the loop: Opus's decoder, from the first frame of an app's voice on */
    pvc_t v;
    uint32_t bits[PVC_WORDS];
} pv_t;
static pv_t *s_b;                    /* the loop's; NULL: no voice */

static pvc_set_t s_set = PVC_SET;
static uint8_t s_sets;               /* s_set has changed: up by one */
static uint32_t s_not_till;          /* could not play: not tried again before this (0: may) */
static uint8_t s_over;
/* Who talks how low, of the last boards heard: an over's pitch, and that of the overs before it. */
static struct { uint8_t id[3]; float now, pitch; } s_who[8];
static uint8_t s_whose[8];           /* the last overs': one of those, and 1; 0: nobody's */

/* since the start, for `voice` */
static struct {
    uint32_t voices, no_ram, no_port, full;
    pvc_count_t n;                   /* of the voices that are over */
    uint32_t blocks, us;             /* the task's time at work */
    uint32_t us_max, gap_max, late;  /* the longest block, the longest between two of them, how often that was heard */
    uint32_t opus, opus_us, opus_max;    /* frames read by Opus, their time, the longest */
    uint32_t stack;                  /* its least free */
    uint32_t before, least, after;   /* internal RAM */
    uint32_t after_at;
} s_t;

static size_t ram(void) { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }

/* ------------------------------------------------------------ the task */
/* The port for this task. What else had it (a game's sound) gives it up as it sees a voice: asked for again, for half a
 * second. */
static bool port_up(void)
{
    i2s_config_t c = {};
    c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    c.sample_rate = PVC_HZ;
    c.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    c.communication_format = I2S_COMM_FORMAT_STAND_MSB;
    c.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    c.dma_buf_count = PVC_WAY;
    c.dma_buf_len = PVC_OUT;
    for (int ms = 5; ; ms *= 2) {
        const esp_err_t e = i2s_driver_install(PORT, &c, 0, nullptr);
        if (e == ESP_OK) return true;
        if (e != ESP_ERR_INVALID_STATE) {            /* (no room for its buffers) */
            ++s_t.no_ram;
            return false;
        }
        if (ms > 320) {
            ++s_t.no_port;
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

/* The apps' voices: the core's word to Opus's decoder. */
static int opus_read(void *arg, const uint8_t *data, int n, int16_t *pcm, bool fec)
{
    void *mem = LOAD(((pv_t *)arg)->opus);
    if (!mem) return -1;
    if (!pcm) {
        opus_dec_start(mem);
        return 0;
    }
    const int64_t t0 = esp_timer_get_time();
    const int got = opus_dec_run(mem, data, n, pcm, PVC_FRAME, fec);
    const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    ++s_t.opus;
    s_t.opus_us += us;
    if (us > s_t.opus_max) s_t.opus_max = us;
    return got;
}

static void task(void *arg)
{
    pv_t *b = (pv_t *)arg;
    pvc_t *v = &b->v;
    const uint32_t sig = i2s_periph_signal[PORT].data_out_sig;
    const bool out = port_up();
    b->failed = !out;
    bool pin = false, has = false;                   /* the pin is to be the voice's; it was, at the last block */
    uint8_t sets = LOAD(s_sets);
    uint32_t heard = millis();                       /* the last frame in */
    int64_t last = esp_timer_get_time();
    while (out) {
        const int64_t t0 = esp_timer_get_time();
        const uint32_t now = millis();
        if (LOAD(b->cut)) {
            STORE(b->r, LOAD(b->w));
            pvc_cut(v);
            STORE(b->cut, false);
        }
        if (sets != LOAD(s_sets)) {
            sets = LOAD(s_sets);
            pvc_path_set(&v->path, &s_set);
        }
        /* the frames that came, of one over: the next over's wait until this one is said */
        const int end = LOAD(b->end);                /* (before them: all that came before it are read) */
        while (b->r != LOAD(b->w) && pvc_put(v, &b->ring[b->r % RING], now)) {
            STORE(b->r, b->r + 1);
            heard = now;
        }
        if ((v->open && v->over == end) || now - heard > 2000) pvc_stop(v);
        if (b->r == LOAD(b->w) && pvc_over(v)) break;
        STORE(b->over, pvc_idle(v) ? -1 : v->over);

        /* the beeper: the Recon's own notes come first, and the rests between them are theirs as well; one that came
         * and went since the last block has taken the pin too */
        const bool notes = shell_sounding() || talk_toning() || (has && !rb_buzz_streaming(sig));
        int who = rb_buzz_stream(sig, pin && !notes);
        has = pin && !notes && who == RB_BUZZ_FREE;
        if (who == RB_BUZZ_FREE && notes) who = RB_BUZZ_OWN;
        if (who == RB_BUZZ_OWN) v->after = notes ? PVC_SOON : PVC_AFTER;
        pvc_run(v, who, now, &pin, b->bits);

        const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        s_t.us += us;
        if (us > s_t.us_max) s_t.us_max = us;
        if (!(s_t.blocks++ & 63)) {
            const uint32_t have = (uint32_t)ram(), st = uxTaskGetStackHighWaterMark(nullptr);
            if (!s_t.least || have < s_t.least) s_t.least = have;
            if (!s_t.stack || st < s_t.stack) s_t.stack = st;
        }
        size_t put;
        i2s_write(PORT, b->bits, sizeof b->bits, &put, portMAX_DELAY);
        const int64_t t1 = esp_timer_get_time();
        const uint32_t gap = (uint32_t)(t1 - last);
        last = t1;
        if (gap > s_t.gap_max) s_t.gap_max = gap;
        if (gap > LATE_US) ++s_t.late;
    }
    if (out) {
        rb_buzz_stream(sig, false);
        i2s_driver_uninstall(PORT);
    }
    STORE(b->over, -1);
    STORE(b->gone, true);
    vTaskDelete(nullptr);
}

/* ------------------------------------------------------------ the loop */
/* The task, on what waits in the ring. */
static bool start(void)
{
    s_t.before = (uint32_t)ram();
    s_t.after = 0;
    if (s_t.before < TAKES + LEFT) return false;
    pvc_init(&s_b->v, &s_set, opus_read, s_b);
    s_b->over = -1;
    s_b->cut = s_b->gone = s_b->failed = false;
    if (xTaskCreatePinnedToCore(task, "voice", STACK, s_b, PRIO, nullptr, 1) != pdPASS) {
        s_b->gone = true;
        return false;
    }
    s_b->want = 0;
    ++s_t.voices;
    return true;
}

static void give_back(uint32_t now, bool failed)
{
    heap_caps_free(s_b->opus);
    heap_caps_free(s_b);
    s_b = nullptr;
    s_t.after_at = now;
    s_not_till = failed ? ms_stamp(now + AGAIN) : 0;
}

uint8_t piezo_voice_next(const uint8_t *id)
{
    uint8_t &whose = s_whose[++s_over % 8];
    whose = 0;
    if (!id) return s_over;
    int at = 0;
    while (at < 7 && memcmp(s_who[at].id, id, 3)) ++at;
    auto w = s_who[at];
    if (memcmp(w.id, id, 3)) {                       /* a new one, for who was heard longest ago */
        memset(&w, 0, sizeof w);
        memcpy(w.id, id, 3);
    }
    if (w.now > 0) w.pitch = w.pitch > 0 ? (w.pitch + w.now) / 2 : w.now;
    w.now = 0;
    for (; at > 0; --at) s_who[at] = s_who[at - 1];  /* the newest first */
    s_who[0] = w;
    for (uint8_t &o : s_whose) o = 0;                /* (they have moved; an over still being said has told its pitch) */
    whose = 1;
    return s_over;
}

/* What the over being said tells of its talker. */
static void hear_who(void)
{
    const int over = piezo_voice_over();
    if (over < 0 || !s_whose[over % 8]) return;
    const pvc_lift_t &u = s_b->v.path.lift;
    if (u.n >= 8 && u.pitch > 0) s_who[s_whose[over % 8] - 1].now = u.pitch;
}
bool piezo_voice_busy(void) { return s_b != nullptr; }
int piezo_voice_over(void) { return s_b ? LOAD(s_b->over) : -1; }

static void tick(uint32_t now);

/* An app's voice: Opus's decoder, once. Begun here too: had only now, after a try that failed, it may be in the middle
 * of an over, where the core does not begin it. */
static void opus_have(void)
{
    if (s_b->opus) return;
    void *mem = heap_caps_malloc(opus_dec_size(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) return;
    opus_dec_start(mem);
    STORE(s_b->opus, mem);
}

void piezo_voice_frame(const talk_frame_t &f, uint8_t over)
{
    const uint32_t now = millis();
    if (!s_b) {
        if (ms_ahead(s_not_till, now, AGAIN)) return;
        s_b = (pv_t *)heap_caps_calloc(1, sizeof *s_b, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_b) return;
        s_b->end = -1;
        s_b->gone = true;                            /* (started below, with its first frame) */
        s_b->over = -1;
    }
    if (s_b->w - LOAD(s_b->r) >= RING) {
        ++s_t.full;
        return;
    }
    if (s_b->end == over) STORE(s_b->end, -1);       /* (a number from 256 overs ago) */
    if (f.codec == TALK_CODEC_OPUS) opus_have();
    pvc_frame_t &in = s_b->ring[s_b->w % RING];
    if (pvc_frame(&in, &f, over)) {
        const float hz = s_whose[over % 8] ? s_who[s_whose[over % 8] - 1].pitch : 0;
        in.voice = hz > 0 ? hz < PVC_VOICE_HZ ? PVC_VOICE_LOW : PVC_VOICE_HIGH : 0;
        STORE(s_b->w, s_b->w + 1);
    }
    tick(now);
}

void piezo_voice_end(uint8_t over)
{
    if (s_b) STORE(s_b->end, (int)over);
}

void piezo_voice_stop(void)
{
    if (!s_b) return;
    if (LOAD(s_b->gone)) s_b->r = s_b->w;
    else STORE(s_b->cut, true);
}

static void tick(uint32_t now)
{
    hear_who();
    if (s_b && LOAD(s_b->gone)) {                    /* its task has left, or there has been none yet */
        const uint32_t *n = (const uint32_t *)&s_b->v.n;
        for (size_t i = 0; i < sizeof s_t.n / 4; ++i) ((uint32_t *)&s_t.n)[i] += n[i];
        memset(&s_b->v.n, 0, sizeof s_b->v.n);       /* (counted: it may be asked again before one starts) */
        if (s_b->failed) {
            give_back(now, true);
        } else if (s_b->r == s_b->w) {
            give_back(now, false);
        } else if (!start()) {                       /* (it did: the first frames, or those that came as it left) */
            /* too little internal RAM: a game's sound gives its own back as it sees a voice, and the next pass finds it */
            if (!s_b->want) {
                s_b->want = ms_stamp(now);
            } else if (ms_since(now, s_b->want, 1000) > WAITS) {
                ++s_t.no_ram;
                give_back(now, true);
            }
        }
    }
    if (!s_b && !s_t.after && ms_since(now, s_t.after_at, 1000) > 1000) s_t.after = (uint32_t)ram();
    /* Foxhunter's beeps with BEEP on have no end: they wait for the voice's. Any other mode's are notices */
    static bool held;
    const bool hold = s_b && fox_hunt_beeps();
    if (hold != held) rb_buzz_modes_hold(held = hold);
}

/* ------------------------------------------------------------ the bench's own talker */
/* `voice test [<lost %>]`: five vowels and an s, as a man says them (pulses through three resonances), and
 * `voice tone <Hz> [<ms>]`: coded as TALK does, a frame each 40 ms, some lost on the way. */
static struct say {
    int left, n, lost, hz;
    uint8_t over;
    uint16_t seq;
    uint32_t at, rnd;
    float ph, lp, y[3][2];
    talk_adpcm_t enc;
    float x[TALK_FRAME_N];
    int16_t pcm[TALK_FRAME_N];
    uint8_t data[TALK_FRAME_N / 2];
} *s_say;                            /* (PSRAM, from the first one on) */

/* Its next frame. */
static talk_frame_t say_frame(say *s)
{
    static const uint16_t k_f[5][3] = { { 730, 1090, 2440 }, { 530, 1840, 2480 }, { 270, 2290, 3010 }, { 570, 840, 2410 }, { 300, 870, 2240 } };
    const int at = s->n % 10, what = s->n / 10 % 6;
    float e = 1e-9f;
    for (int i = 0; i < TALK_FRAME_N; ++i) {
        s->rnd = s->rnd * 1103515245u + 12345u;
        const float noise = (float)(int32_t)s->rnd / 2147483648.0f;
        float v;
        if (s->hz) {
            s->ph += (float)s->hz / TALK_RATE;
            s->ph -= floorf(s->ph);
            v = sinf(6.2831853f * s->ph);
        } else if (what == 5) {
            v = noise - 0.9f * s->lp;
            s->lp = noise;
        } else {
            s->ph += (125.0f - 2.5f * (at + (float)i / TALK_FRAME_N)) / TALK_RATE;
            v = 0.02f * noise;
            if (s->ph >= 1) s->ph -= 1, v += 1;
            v = s->lp += 0.35f * (v - s->lp);
            for (int k = 0; k < 3; ++k) {
                const float r = expf(-3.1415927f * (60 + 30 * k) / TALK_RATE), c = 2 * r * cosf(6.2831853f * k_f[what][k] / TALK_RATE);
                v = (1 - r) * v + c * s->y[k][0] - r * r * s->y[k][1];
                s->y[k][1] = s->y[k][0];
                s->y[k][0] = v;
            }
        }
        s->x[i] = v;
        e += v * v;
    }
    const bool still = !s->hz && at >= 8;            /* two frames of ten: a pause */
    const float g = (still ? 0.0005f : what == 5 && !s->hz ? 0.03f : 0.09f) * 32767.0f / sqrtf(e / TALK_FRAME_N);
    for (int i = 0; i < TALK_FRAME_N; ++i) {
        const float v = s->x[i] * g;
        s->pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
    }
    talk_frame_t f = {};
    f.codec = TALK_CODEC_ADPCM;
    f.seq = s->seq++;
    f.st = s->enc;
    talk_adpcm_encode(&s->enc, s->pcm, TALK_FRAME_N, s->data);
    f.data = s->data;
    f.ndata = TALK_FRAME_N / 2;
    ++s->n;
    --s->left;
    return f;
}

static void sweep_run(uint32_t now);

void piezo_voice_service(uint32_t now)
{
    tick(now);
    sweep_run(now);
    say *s = s_say;
    if (!s || s->left <= 0 || (int32_t)(now - s->at) < 0) return;
    s->at += TALK_FRAME_MS;
    talk_frame_t f = say_frame(s);
    if (!s->left) f.flags = TALK_F_END;
    if (f.seq && s->left && (int)(s->rnd >> 16) % 100 < s->lost) return;
    piezo_voice_frame(f, s->over);
}

static bool bench_say(int frames, int lost, int hz)
{
    if (!s_say && !(s_say = (say *)heap_caps_malloc(sizeof *s_say, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))) return false;
    memset(s_say, 0, sizeof *s_say);
    talk_adpcm_init(&s_say->enc);
    s_say->rnd = 2026;
    s_say->left = frames;
    s_say->lost = lost;
    s_say->hz = hz;
    s_say->over = piezo_voice_next(nullptr);
    s_say->at = millis();
    s_not_till = 0;
    return true;
}

/* `voice in <base64>`: a frame of TALK's as it goes over the air (talk_core.h), from a script on a computer: a real
 * voice with no second board. No answer: twenty-five come a second. */
static void bench_in(const String &b64)
{
    static int sess = -1;
    static uint8_t over;
    static uint16_t seq;
    uint8_t body[TALK_BODY_MAX + 4];
    size_t n = 0;
    talk_frame_t f;
    if (mbedtls_base64_decode(body, sizeof body, &n, (const unsigned char *)b64.c_str(), b64.length()) != 0 ||
        !talk_frame_parse(body, (int)n, &f)) {
        Serial.println("ERR voice in: not a frame of TALK's");
        return;
    }
    if (f.sess != sess || (int16_t)(f.seq - seq) < -25) {
        if (sess >= 0) piezo_voice_end(over);
        static const uint8_t k_bench[3] = { 0, 0, 1 };
        over = piezo_voice_next(k_bench);
        s_not_till = 0;
    }
    sess = f.sess;
    seq = f.seq;
    piezo_voice_frame(f, over);
}

/* `voice time`: how long 4 ms of it take, and with a lost frame to make, with nothing played. Holds the loop for about
 * a tenth of a second. */
static void bench_time(void)
{
    pv_t *b = (pv_t *)heap_caps_calloc(1, sizeof *b, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!b || !bench_say(20, 0, 0)) {
        heap_caps_free(b);
        Serial.println("ERR voice time: no memory");
        return;
    }
    const uint32_t begin = micros();
    pvc_init(&b->v, &s_set, nullptr, nullptr);
    const uint32_t start = micros() - begin;
    uint32_t sum[2] = { 0, 0 }, most[2] = { 0, 0 }, many[2] = { 0, 0 };
    bool pin = false;
    for (int k = 0; k < 200; ++k) {
        if (k % 10 == 0) {                           /* a frame, every fourth lost */
            const talk_frame_t f = say_frame(s_say);
            pvc_frame_t p;
            if (f.seq % 4 != 3 && pvc_frame(&p, &f, 1)) pvc_put(&b->v, &p, (uint32_t)k * 4);
        }
        const uint32_t made = b->v.n.bridged + b->v.n.held, t0 = micros();
        pvc_run(&b->v, PVC_FREE, (uint32_t)k * 4, &pin, b->bits);
        const uint32_t us = micros() - t0;
        const int i = b->v.n.bridged + b->v.n.held != made;
        sum[i] += us;
        ++many[i];
        if (us > most[i]) most[i] = us;
    }
    heap_caps_free(b);
    Serial.printf("VOICE TIME {\"us\":[%lu,%lu],\"with_a_hole\":[%lu,%lu],\"holes\":%lu,\"of\":%d,\"start\":%lu}\n",
                  (unsigned long)(many[0] ? sum[0] / many[0] : 0), (unsigned long)most[0],
                  (unsigned long)(many[1] ? sum[1] / many[1] : 0), (unsigned long)most[1], (unsigned long)many[1], PVC_BLOCK_US, (unsigned long)start);
}

static float to_db(float x) { return 20.0f * log10f(x + 1e-6f); }

/* `voice sweep [<from> <to> [<steps>]]`: the beeper measured by the Recon's own microphone. Its loudest square at each
 * pitch, a tenth of a second of it heard, and of that the pitch alone (Goertzel's way), dB under full scale. A rising
 * whistle, some 10 s; nothing heard is kept. */
#define SWEEP_MOST 64
#define SWEEP_N    3072              /* samples heard of each: 96 ms */
#define SWEEP_WAIT 110               /* ms before them: what the microphone still had, and the beeper's own start */
static struct sweep {
    int n, i;
    uint32_t at;
    float hz[SWEEP_MOST], db[SWEEP_MOST];
    uint32_t left;                   /* samples to hear yet: the loop sets it, the microphone's task counts it down */
    float c, s1, s2;
} *s_sweep;

static void sweep_hear(const int16_t *pcm, int n, uint32_t rate)
{
    (void)rate;
    sweep *s = s_sweep;
    uint32_t left = s ? LOAD(s->left) : 0;
    if (!left) return;
    float s1 = s->s1, s2 = s->s2;
    for (int i = 0; i < n && left; ++i, --left) {
        const float v = s->c * s1 - s2 + pcm[i];
        s2 = s1;
        s1 = v;
    }
    s->s1 = s1;
    s->s2 = s2;
    STORE(s->left, left);
}

static void sweep_pitch(uint32_t now)
{
    sweep *s = s_sweep;
    rb_buzz_note((uint16_t)s->hz[s->i], 512);
    s->at = now + SWEEP_WAIT;
}

static void sweep_run(uint32_t now)
{
    sweep *s = s_sweep;
    if (!s || (int32_t)(now - s->at) < 0) return;
    if (s->i < 0) {                                  /* the microphone comes up */
        if (mic_state() != MIC_RUN && now - s->at < 1500) return;
        s->i = 0;
        sweep_pitch(now);
        return;
    }
    if (s->c == 0) {                                 /* (its start is over) */
        s->s1 = s->s2 = 0;
        s->c = 2 * cosf(6.2831853f * (uint16_t)s->hz[s->i] / (mic_rate() ? mic_rate() : MIC_RATE));
        STORE(s->left, (uint32_t)SWEEP_N);
        return;
    }
    if (LOAD(s->left) && now - s->at < 1000) return;
    s->db[s->i] = LOAD(s->left) ? -140 : to_db(2 * sqrtf(fabsf(s->s1 * s->s1 + s->s2 * s->s2 - s->c * s->s1 * s->s2)) / SWEEP_N / 32768);
    s->left = 0;
    s->c = 0;
    if (++s->i < s->n) {
        sweep_pitch(now);
        return;
    }
    rb_buzz_note(0, 0);
    mic_set_key_tap(nullptr);
    mic_want(MIC_BY_KEY, false);
    Serial.print("SWEEP {\"hz\":[");
    for (int i = 0; i < s->n; ++i) Serial.printf(i ? ",%d" : "%d", (int)s->hz[i]);
    Serial.print("],\"db\":[");
    for (int i = 0; i < s->n; ++i) Serial.printf(i ? ",%.1f" : "%.1f", s->db[i]);
    Serial.println("]}");
    s_sweep = nullptr;
    vTaskDelay(pdMS_TO_TICKS(40));                   /* (the microphone's task may be in sweep_hear still) */
    heap_caps_free(s);
}

static void sweep_start(float from, float to, int steps)
{
    if (s_sweep || s_b || !rb_buzz_on() || mic_state() == MIC_RUN) {
        Serial.println("ERR voice sweep: the BUZZER is off, or the beeper or the microphone is in use");
        return;
    }
    sweep *s = (sweep *)heap_caps_calloc(1, sizeof *s, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s) return;
    s->n = steps < 2 ? 2 : steps > SWEEP_MOST ? SWEEP_MOST : steps;
    for (int i = 0; i < s->n; ++i) s->hz[i] = from * powf(to / from, (float)i / (s->n - 1));
    s->i = -1;
    s->at = millis() + 100;
    s_sweep = s;
    mic_set_key_tap(sweep_hear);
    mic_want(MIC_BY_KEY, true);
    Serial.printf("OK voice sweep: %d pitches, %d to %d Hz\n", s->n, (int)from, (int)to);
}

static void status(void)
{
    pvc_count_t n = s_t.n;
    const pv_t *b = s_b;
    if (b) {
        const uint32_t *now = (const uint32_t *)&b->v.n;
        for (size_t i = 0; i < sizeof n / 4; ++i) ((uint32_t *)&n)[i] += now[i];
    }
    Serial.printf("VOICE {\"on\":%d,\"buzzer\":%d,\"state\":\"%s\",\"set\":{\"up\":%.0f,\"net\":%.0f,\"drive\":%.1f,\"warm\":%.1f},",
                  talk_voice() ? 1 : 0, rb_buzz_on() ? 1 : 0, !b ? "idle" : LOAD(b->over) < 0 ? "starts" : "plays", s_set.up, s_set.net, s_set.drive, s_set.warm);
    Serial.printf("\"level\":%.1f,\"gain\":%.1f,\"pitch\":%.0f,\"moved\":%.2f,\"behind\":%d,", b ? to_db(b->v.path.lev) : -120.0f,
                  b ? to_db(b->v.path.gain) : 0.0f, b ? b->v.path.lift.pitch : 0.0f, b && s_set.up > 0 ? b->v.path.lift.rate : 1.0f,
                  b ? pvc_behind(&b->v) : 0);
    Serial.printf("\"voices\":%lu,\"frames\":%lu,\"bridged\":%lu,\"held\":%lu,\"late\":%lu,\"copies\":%lu,\"skipped\":%lu,\"cut\":%lu,"
                  "\"bad\":%lu,\"full\":%lu,\"dry_ms\":%lu,\"wait_ms\":%lu,\"notices\":%lu,",
                  (unsigned long)s_t.voices, (unsigned long)n.frames, (unsigned long)n.bridged, (unsigned long)n.held, (unsigned long)n.late,
                  (unsigned long)n.copies, (unsigned long)n.skipped, (unsigned long)n.cut, (unsigned long)n.bad, (unsigned long)s_t.full,
                  (unsigned long)n.dry * 4, (unsigned long)n.wait * 4, (unsigned long)n.notices);
    Serial.printf("\"opus\":{\"frames\":%lu,\"us\":[%lu,%lu]},\"task\":{\"us\":[%lu,%lu],\"gap_ms\":%.1f,\"late\":%lu,\"stack\":%lu},\"ram\":{\"now\":%lu,\"before\":%lu,\"least\":%lu,\"after\":%lu},"
                  "\"silent\":{\"memory\":%lu,\"port\":%lu}}\n",
                  (unsigned long)s_t.opus, (unsigned long)(s_t.opus ? s_t.opus_us / s_t.opus : 0), (unsigned long)s_t.opus_max,
                  (unsigned long)(s_t.blocks ? s_t.us / s_t.blocks : 0), (unsigned long)s_t.us_max, s_t.gap_max / 1000.0f, (unsigned long)s_t.late,
                  (unsigned long)s_t.stack, (unsigned long)ram(), (unsigned long)s_t.before, (unsigned long)s_t.least, (unsigned long)s_t.after,
                  (unsigned long)s_t.no_ram, (unsigned long)s_t.no_port);
}

bool piezo_voice_console(const String &verb, const String &rest)
{
    if (verb != "voice") return false;
    char a[8] = "", name[8] = "";
    float x = 0, y = 0;
    const int n = sscanf(rest.c_str(), "%7s %f %f", a, &x, &y);
    if (n <= 0) {
        status();
    } else if (!strcmp(a, "in")) {
        bench_in(rest.substring(3));
    } else if (!strcmp(a, "test")) {
        const int lost = n > 1 ? (int)x : 0;
        if (bench_say(60, lost, 0)) Serial.printf("OK voice test: 2.4 s, %d %% of it lost\n", lost);
    } else if (!strcmp(a, "tone") && n > 1 && x >= 50 && x < TALK_RATE / 2) {
        const int ms = n > 2 && y > 0 ? (int)y : 1000;
        if (bench_say(ms / TALK_FRAME_MS + 1, 0, (int)x)) Serial.printf("OK voice tone %d Hz, %d ms\n", (int)x, ms);
    } else if (!strcmp(a, "sweep")) {
        int steps = 41;
        if (n < 3 || x < 100 || y > 12000 || y <= x) x = 700, y = 7000;
        sscanf(rest.c_str(), "%*s %*f %*f %d", &steps);
        sweep_start(x, y, steps);
    } else if (!strcmp(a, "time")) {
        bench_time();
    } else if (!strcmp(a, "stop")) {
        if (s_say) s_say->left = 0;
        piezo_voice_stop();
        Serial.println("OK voice stop");
    } else if (!strcmp(a, "clear")) {
        memset(&s_t, 0, sizeof s_t);
        Serial.println("OK voice clear");
    } else if (!strcmp(a, "set") && sscanf(rest.c_str(), "%*s %7s %f", name, &x) == 2) {
        static const struct { const char *name; float pvc_set_t::*at; float lo, hi; } k[] = {
            { "warm", &pvc_set_t::warm, 0, 6 },
            { "up", &pvc_set_t::up, 0, 60 }, { "net", &pvc_set_t::net, 0, 1 }, { "drive", &pvc_set_t::drive, -12, 24 },
        };
        bool known = false;
        for (const auto &e : k)
            if (!strcmp(name, e.name) && x >= e.lo && x <= e.hi) s_set.*e.at = x, known = true;
        STORE(s_sets, (uint8_t)(s_sets + 1));
        if (known) status();
        else Serial.println("ERR usage: voice set up <0-60 %> | net <0|1> | drive <-12-24 dB> | warm <0-6 dB>");
    } else {
        Serial.println("ERR usage: voice | voice test [<lost %>] | voice tone <Hz> [<ms>] | voice sweep [<from> <to> [<steps>]] | voice in <base64> | voice time | "
                       "voice set <up|net|drive|warm> <n> | voice stop | voice clear   (on or off: talk voice on|off)");
    }
    return true;
}

#endif /* PIEZO_VOICE */
