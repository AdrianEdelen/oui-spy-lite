/**
 * talk_opus.cpp - this Recon's own microphone as Opus (talk_opus.h): the encoder's task, what it takes and gives back,
 * and the bench's `talk codec time`.
 */
#include "talk_opus.h"

#if TALK_OPUS_TX

#include <Arduino.h>
#include <esp_expression_with_stack.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <math.h>
#include <string.h>

#include "ms_time.h"
#include "opus_enc.h"          /* lib/opus_enc */
#include "piezo_voice.h"
#include "talk_core.h"

#include "rb_out_redirect.h"   /* last: `talk codec time` answers the phone too */

static_assert(OPUS_ENC_HZ == TALK_WIDE_RATE && OPUS_ENC_N == TALK_WIDE_N && OPUS_ENC_BYTES == TALK_OPUS_MAX,
              "a packet of Opus's is a frame of TALK's");

#define STACK    3072                /* its own stack: the way to the large one, and where its FPU registers are kept */
#define PRIO     4                   /* under the radios and the USB link, over the maps and the SDR */
#define CORE     0
#define TAKES    (STACK + 1024)      /* internal RAM */
#define LEFT     (44 * 1024)         /* ... and what stays for the radios */
#define WAITS    150                 /* ms: a voice being said gives its own back in that time, */
#define SETTLES  20                  /* and the last of it a moment after it is done (FreeRTOS clears a task away) */
#define LOOK_MS  2                   /* how often it looks for a frame */
#define BEHIND   3                   /* so many wait after the one it takes: that one the quick way */
#define BENCH    63                  /* frames of `talk codec time` */

#define LOAD(x)     __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)

/* the loop's */
static bool s_want;                  /* a voice needs it */
static uint32_t s_since;             /* ... since then */
static bool s_here;                  /* its task is, or was and has not been cleared away */
static void *s_mem;                  /* its PSRAM */
static SemaphoreHandle_t s_lock;     /* (what goes over to a stack in PSRAM has to have one) */

/* the loop's before the task is made, the task's while it is here */
static uint8_t *s_stack;
static void *s_opus;
static bool s_quit, s_gone;          /* the loop: go; the task: it has */
static int s_bench = -1;             /* `talk codec time`: the complexity; -1 a voice */

/* since the start */
typedef struct {
    uint32_t frames, late, quick;    /* packed; after the next one was there already; the quick way */
    uint32_t bytes, bytes_max, us_max;
    uint64_t us;
    uint32_t stack, own;             /* the least free of both its stacks */
    uint32_t before, least;          /* internal RAM */
    uint32_t no_ram;
} numbers_t;
static numbers_t s_n, s_t;           /* the voices', the bench's */

static uint32_t ram(void) { return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
static void least(uint32_t *to, uint32_t v) { if (!*to || v < *to) *to = v; }

/* ------------------------------------------------------------ the task */
static void pack(numbers_t *n, const int16_t *pcm, uint8_t *packet, int *got, int complexity)
{
    const int64_t t0 = esp_timer_get_time();
    *got = opus_enc_run(s_opus, pcm, packet, complexity);
    const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    n->us += us;
    if (us > n->us_max) n->us_max = us;
    n->bytes += (uint32_t)*got;
    if ((uint32_t)*got > n->bytes_max) n->bytes_max = (uint32_t)*got;
    if (!(n->frames++ & 15)) least(&n->least, ram());
}

/* The bench's voice: five vowels (pulses through three resonances) and an s, 320 ms each and 80 of rest, a room's noise
 * under it all. */
typedef struct { uint32_t rnd; float ph, lp, y[3][2]; } say_t;
static void say(say_t *s, int k, int16_t *pcm)
{
    static const uint16_t k_f[5][3] = { { 730, 1090, 2440 }, { 530, 1840, 2480 }, { 270, 2290, 3010 }, { 570, 840, 2410 }, { 300, 870, 2240 } };
    const int at = k % 10, what = k / 10 % 6;
    float r[3], c[3];
    for (int i = 0; i < 3; ++i) {
        r[i] = expf(-3.1415927f * (60 + 30 * i) / TALK_WIDE_RATE);
        c[i] = 2 * r[i] * cosf(6.2831853f * k_f[what % 5][i] / TALK_WIDE_RATE);
    }
    for (int i = 0; i < TALK_WIDE_N; ++i) {
        s->rnd = s->rnd * 1103515245u + 12345u;
        const float noise = (float)(int32_t)s->rnd / 2147483648.0f;
        float v = 0;
        if (what == 5) {
            v = 2000 * (noise - 0.9f * s->lp);
            s->lp = noise;
        } else {
            s->ph += (125.0f - 2.5f * (at + (float)i / TALK_WIDE_N)) / TALK_WIDE_RATE;
            if (s->ph >= 1) s->ph -= 1, v = 90000;
            v = s->lp += 0.35f * (v - s->lp);
            for (int q = 0; q < 3; ++q) {
                v = (1 - r[q]) * v + c[q] * s->y[q][0] - r[q] * r[q] * s->y[q][1];
                s->y[q][1] = s->y[q][0];
                s->y[q][0] = v;
            }
            v *= 12;
        }
        if (at >= 8) v = 0;
        v += 30 * noise;
        pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
    }
}

static void bench(void)
{
    int16_t pcm[TALK_WIDE_N];
    uint8_t packet[OPUS_ENC_BYTES];
    say_t s = {};
    s.rnd = 2026;
    opus_enc_start(s_opus);
    int64_t next = esp_timer_get_time();
    for (int k = 0, n; k < BENCH && !LOAD(s_quit); ++k) {
        say(&s, k, pcm);
        pack(&s_t, pcm, packet, &n, s_bench);
        next += TALK_FRAME_MS * 1000;                        /* (longer than that: at once, but for what else is to run) */
        const int64_t left = next - esp_timer_get_time();
        if (left < 0) ++s_t.late;
        vTaskDelay(pdMS_TO_TICKS(left > 2000 ? left / 1000 : 2));
    }
}

/* The frames that wait, one after another, till it is told to go. */
static void voice(void)
{
    uint8_t packet[OPUS_ENC_BYTES];
    talk_opus_in_t f;
    while (!LOAD(s_quit)) {
        if (!talk_opus_next(&f)) {
            vTaskDelay(pdMS_TO_TICKS(LOOK_MS));
            continue;
        }
        if (f.first) opus_enc_start(s_opus);
        const bool quick = f.behind >= BEHIND;
        int n;
        pack(&s_n, f.pcm, packet, &n, quick ? 0 : OPUS_ENC_COMPLEXITY);
        s_n.quick += quick;
        s_n.late += ms_since(millis(), f.ms, 1000) > TALK_FRAME_MS;
        talk_opus_packed(packet, n);
        vTaskDelay(1);                                       /* with always one more to do: the core's idle task, its watchdog, has to run */
    }
}

/* On the large stack. */
static void work(void)
{
    if (s_bench >= 0) bench();
    else voice();
    least(s_bench >= 0 ? &s_t.stack : &s_n.stack, uxTaskGetStackHighWaterMark(nullptr));
}

static void task(void *)
{
    esp_execute_shared_stack_function(s_lock, s_stack, OPUS_ENC_STACK, work);
    least(s_bench >= 0 ? &s_t.own : &s_n.own, uxTaskGetStackHighWaterMark(nullptr));
    STORE(s_gone, true);
    vTaskDelete(nullptr);
}

/* ------------------------------------------------------------ the loop */
enum { MADE, NOT_YET, NEVER };       /* NOT_YET: internal RAM is short */
static int make(numbers_t *n, int bench)
{
    n->before = ram();
    if (n->before < TAKES + LEFT) return NOT_YET;
    if (!s_lock && !(s_lock = xSemaphoreCreateMutex())) return NEVER;
    s_mem = heap_caps_malloc(16 + OPUS_ENC_STACK + opus_enc_size(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mem) return NEVER;
    s_stack = (uint8_t *)(((uintptr_t)s_mem + 15) & ~(uintptr_t)15);
    s_opus = s_stack + OPUS_ENC_STACK;
    if (bench < 0) talk_opus_begins();
    s_bench = bench;
    s_quit = s_gone = false;
    s_here = true;
    if (xTaskCreatePinnedToCore(task, "opus", STACK, nullptr, PRIO, nullptr, CORE) == pdPASS) return MADE;
    heap_caps_free(s_mem);
    s_here = false;
    return NEVER;
}

static void bench_done(void)
{
    const numbers_t &n = s_t;
    Serial.printf("TALK OPUS {\"complexity\":%d,\"frames\":%lu,\"us\":[%lu,%lu],\"of\":%d,\"over\":%lu,\"bytes\":[%lu,%lu],\"stack\":[%lu,%lu],"
                  "\"psram\":%lu,\"ram\":[%lu,%lu]}\n",
                  s_bench, (unsigned long)n.frames, (unsigned long)(n.frames ? n.us / n.frames : 0), (unsigned long)n.us_max,
                  TALK_FRAME_MS * 1000, (unsigned long)n.late, (unsigned long)(n.frames ? n.bytes / n.frames : 0),
                  (unsigned long)n.bytes_max, (unsigned long)n.stack, (unsigned long)n.own,
                  (unsigned long)(16 + OPUS_ENC_STACK + opus_enc_size()), (unsigned long)n.before, (unsigned long)n.least);
}

void talk_opus_service(uint32_t now)
{
    if (s_here) {
        if (s_want && s_bench >= 0) STORE(s_quit, true);     /* a voice comes first */
        if (!LOAD(s_gone)) return;
        heap_caps_free(s_mem);
        s_here = false;
        if (s_bench >= 0) bench_done();
    }
    if (!s_want) return;
    const int got = make(&s_n, -1);
    if (got == NEVER || (got == NOT_YET && ms_since(now, s_since, 1000) > (piezo_voice_busy() ? WAITS : SETTLES))) {
        ++s_n.no_ram;
        s_want = false;
    }
}

bool talk_opus_start(void)
{
    if (s_want) return true;
    s_want = true;
    s_since = millis();
    talk_opus_service(s_since);
    return s_want;
}

void talk_opus_stop(void)
{
    s_want = false;
    if (s_here && s_bench < 0) STORE(s_quit, true);
}

bool talk_opus_here(void) { return s_want; }

bool talk_opus_time(int complexity)
{
    if (s_want || s_here) return false;
    memset(&s_t, 0, sizeof s_t);
    return make(&s_t, complexity < 0 ? OPUS_ENC_COMPLEXITY : complexity > 10 ? 10 : complexity) == MADE;
}

void talk_opus_numbers(char *out, size_t cap)
{
    const numbers_t &n = s_n;
    snprintf(out, cap, "{\"frames\":%lu,\"late\":%lu,\"quick\":%lu,\"bytes\":[%lu,%lu],\"us\":[%lu,%lu],\"stack\":[%lu,%lu],\"ram\":[%lu,%lu],\"no_ram\":%lu}",
             (unsigned long)n.frames, (unsigned long)n.late, (unsigned long)n.quick, (unsigned long)(n.frames ? n.bytes / n.frames : 0),
             (unsigned long)n.bytes_max, (unsigned long)(n.frames ? n.us / n.frames : 0), (unsigned long)n.us_max, (unsigned long)n.stack,
             (unsigned long)n.own, (unsigned long)n.before, (unsigned long)n.least, (unsigned long)n.no_ram);
}

#endif /* TALK_OPUS_TX */
