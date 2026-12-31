/*
 * boot_art.cpp - the power-on clip (tools/make_boot_art.py): the colonelpanic.tech sticker
 * over the night sky, the board's art filling in piece by piece, then the OUI SPY RECON
 * banner; 3.7 s at 30 fps. Each frame is a JPEG in flash, decoded by clip_jpg.h.
 *
 * It plays by itself while the rest of the start runs behind it: Bluetooth and the phone, the mode,
 * the mesh, the C5, the card (shell.cpp shell_init, boot_over). The user, 2026-12-12: "while the thing
 * does its booting screen, it should be doing its setup ... so when the thing shows menu, its all good
 * to go". Two tasks, so that it runs smoothly all the same: one decodes ahead, AHEAD frames into PSRAM,
 * on the radios' core at the lowest priority, whenever that has nothing better to do (as Bluetooth and
 * Wi-Fi start it has plenty, 0.2 s at a time); the other puts each frame on the panel when it is due,
 * over the start's own work on the other core, which costs it a tenth. A frame that is late is left out.
 *
 * It has the panel to itself meanwhile; what the shell draws waits in its copy of the screen and goes up
 * whole after it (boot_show). The bus it shares with the SD card, whose commands go between its strips:
 * it takes no shell_spi_lock, which a mount holds from its first command to its last. A tap or either
 * button skips what is left of it, once the rest of the start is done.
 *
 * The NeoPixels breathe through it, slowly, the front and the back each its own colour
 * (feedback_boot: one look to the C5, which animates it; no colour per frame, so nothing flashes),
 * and the screen's look fades in after it. Nothing from the motor or the piezo while it plays (the
 * user, 2026-12-09: "it shouldn't vibrate during our boot animation"): the chime and its pulses come
 * with the first screen (shell.cpp, boot_chime_core.h). Its last frame stays up until then.
 */
#pragma GCC optimize("O2")              /* (the rest is built for size) */
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "shell.h"
#include "boot_art_data.h"
#include "clip_jpg.h"

#if BOOT_ART_W != LCD_W || BOOT_ART_H != LCD_H
#error "boot_art_data.h is not the panel's size: run tools/make_boot_art.py"
#endif

#define AHEAD   8                       /* frames decoded before their time: a quarter of a second */
#define STRIP_H 8                       /* rows on their way to the panel at once */
#define FRAME   (LCD_W * LCD_H)

static bool skip_wanted(void)
{
    return digitalRead(PIN_BTN_A) == LOW || digitalRead(PIN_BTN_B) == LOW || digitalRead(PIN_TP_INT) == LOW;
}

#define CLIP_STACK 3072

/* All the clip needs, one piece of internal RAM for as long as it plays. */
struct ClipRam {
    StackType_t decode[CLIP_STACK / sizeof(StackType_t)];   /* first: aligned as the piece is */
    StackType_t show[CLIP_STACK / sizeof(StackType_t)];
    uint16_t strip[2][LCD_W * STRIP_H];                     /* one fills while the other goes out */
    clip_jpg_t jpg;
    StaticTask_t tcb[2];
};

static struct {
    ClipRam *ram;                       /* held from its start to shell_boot_art_free */
    uint16_t *ahead;                    /* ... with these, AHEAD frames in PSRAM */
    TaskHandle_t decode, show;
    int is[AHEAD];                      /* which frame each of them is */
    volatile int made, gone;            /* frames decoded; shown, or left out */
    volatile uint32_t t0;               /* the clip's time 0, its first frame on its way; 0: not yet */
    volatile bool on;                   /* playing: the panel is the clip's */
    volatile bool ready;                /* the rest of the start is done: a press ends the clip */
    volatile bool stop;                 /* end it now */
    volatile bool broke;
    int64_t first, end;                 /* its first frame on the panel, and its end */
    uint32_t ms, busy, longest;         /* what it did: shell_boot_art_free says it */
    int shown;
    bool skipped;
} s_clip;

/* n bytes from the far end of the largest piece of such RAM. Bluetooth, Wi-Fi, the mesh and the card
 * take theirs while the clip plays, from the near end; its own, given back after it, joins what is left
 * of the piece instead of staying a hole in the middle of it. */
static void *far_alloc(size_t n, uint32_t caps)
{
    const size_t big = heap_caps_get_largest_free_block(caps), room = n + 2048;   /* 2 KB: the heap rounds a request up as it looks */
    void *fill = big > room + 1024 ? heap_caps_malloc(big - room, caps) : nullptr;
    void *p = heap_caps_aligned_alloc(16, n, caps);
    heap_caps_free(fill);
    return p;
}

/* The frame that is due: 0 until the clip has begun. */
static int due(void)
{
    const uint32_t t0 = s_clip.t0;
    return t0 ? (int)((uint64_t)(millis() - t0) * BOOT_ART_FPS / 1000) : 0;
}

static void decode_task(void *)
{
    for (int f = 0; f < BOOT_ART_FRAMES && !s_clip.stop;) {
        if (s_clip.made - s_clip.gone >= AHEAD) { vTaskDelay(2); continue; }       /* enough of them */
        const int d = due();
        if (s_clip.t0 && f <= d) { f = d + 1; continue; }           /* behind: on with one that has not been due yet */
        const int at = s_clip.made % AHEAD;
        const uint32_t a = micros();
        if (!clip_jpg(&s_clip.ram->jpg, k_boot_art_jpg + k_boot_art_at[f], k_boot_art_at[f + 1] - k_boot_art_at[f],
                      s_clip.ahead + at * FRAME, LCD_W, LCD_H)) { s_clip.broke = true; break; }
        s_clip.busy += micros() - a;
        s_clip.is[at] = f++;
        __sync_synchronize();
        ++s_clip.made;
        vTaskDelay(1);                                              /* this core's idle task has its turn (its watchdog) */
    }
    vTaskSuspend(nullptr);                                          /* shell_boot_art_free ends it */
}

static void put(const uint16_t *frame)
{
    for (int y = 0, i = 0; y < LCD_H; y += STRIP_H, i ^= 1) {
        const int h = LCD_H - y < STRIP_H ? LCD_H - y : STRIP_H;
        memcpy(s_clip.ram->strip[i], frame + y * LCD_W, (size_t)h * LCD_W * 2);
        shell_clip_strip(y, h, s_clip.ram->strip[i]);
    }
    shell_clip_strip_end();
}

static void show_task(void *)
{
    bool pressed = false;
    uint32_t was = 0;
    while (!s_clip.stop) {
        if (s_clip.t0 && millis() - s_clip.t0 > 200 && skip_wanted()) pressed = true;      /* not the press that powered it up */
        if (pressed && s_clip.ready) { s_clip.skipped = true; break; }
        const int d = due(), made = s_clip.made;
        if (d >= BOOT_ART_FRAMES) break;
        __sync_synchronize();
        int n = s_clip.gone;
        while (n + 1 < made && s_clip.is[(n + 1) % AHEAD] <= d) ++n;                        /* the last one that is due */
        if (n >= made || s_clip.is[n % AHEAD] > d) {
            if (s_clip.broke && n >= made) break;
            vTaskDelay(1);
            continue;
        }
        s_clip.gone = n;                                            /* (those before it may be written over, this one not yet) */
        const uint32_t now = millis();
        if (!s_clip.t0) s_clip.t0 = now ? now : 1;
        else if (now - was > s_clip.longest) s_clip.longest = now - was;
        was = now;
        const uint16_t *shown=s_clip.ahead + n % AHEAD * FRAME;
        shell_glass_boot_frame(s_clip.is[n % AHEAD]);
        put(shown);
        if (!s_clip.first) s_clip.first = esp_timer_get_time();     /* its first frame on the panel */
        s_clip.gone = n + 1;
        ++s_clip.shown;
    }
    s_clip.end = esp_timer_get_time();
    s_clip.ms = s_clip.t0 ? millis() - s_clip.t0 : 0;
    s_clip.stop = true;                                             /* the other one too */
    s_clip.on = false;
    vTaskSuspend(nullptr);
}

bool shell_boot_art_start(void)
{
    s_clip.ram = (ClipRam *)far_alloc(sizeof(ClipRam), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s_clip.ahead = (uint16_t *)far_alloc(AHEAD * FRAME * 2, MALLOC_CAP_SPIRAM);
    if (!s_clip.ram || !s_clip.ahead) {
        heap_caps_free(s_clip.ram);
        heap_caps_free(s_clip.ahead);
        s_clip.ram = nullptr;
        s_clip.ahead = nullptr;
        Serial.println("[BOOT] art: no room to play it");
        return false;
    }
    s_clip.on = true;
    s_clip.decode = xTaskCreateStaticPinnedToCore(decode_task, "clip", CLIP_STACK, nullptr, 1, s_clip.ram->decode, &s_clip.ram->tcb[0], 0);
    s_clip.show = xTaskCreateStaticPinnedToCore(show_task, "clip show", CLIP_STACK, nullptr, 6, s_clip.ram->show, &s_clip.ram->tcb[1], 1);
    if (!s_clip.decode || !s_clip.show) s_clip.stop = true;         /* (the other one ends itself) */
    if (!s_clip.show) s_clip.on = false;
    return s_clip.on;
}

bool shell_boot_art_on(void) { return s_clip.on; }
void shell_boot_art_ready(bool ready) { s_clip.ready = ready; }

/* A task that has suspended itself, off its stack: ended. What was left of the stack. */
static unsigned ended(TaskHandle_t *t)
{
    if (!*t) return 0;
    while (eTaskGetState(*t) != eSuspended) delay(1);
    const unsigned left = (unsigned)uxTaskGetStackHighWaterMark(*t);
    vTaskDelete(*t);
    *t = nullptr;
    return left;
}

void shell_boot_art_free(int64_t *first_us, int64_t *end_us)
{
    s_clip.stop = true;
    while (s_clip.on) delay(2);                                     /* the frame under way */
    const bool played = s_clip.show;
    const unsigned a = ended(&s_clip.show), b = ended(&s_clip.decode);
    if (played)
        Serial.printf("[BOOT] art: %d of %d frames in %lu ms, the longest up for %lu ms; %lu ms to decode one, stacks %u and %u B left%s\n",
                      s_clip.shown, BOOT_ART_FRAMES, (unsigned long)s_clip.ms, (unsigned long)s_clip.longest,
                      (unsigned long)(s_clip.made ? s_clip.busy / s_clip.made / 1000 : 0), a, b,
                      s_clip.broke ? ", a frame did not decode" : s_clip.skipped ? ", skipped" : "");
    heap_caps_free(s_clip.ram);
    heap_caps_free(s_clip.ahead);
    s_clip.ram = nullptr;
    s_clip.ahead = nullptr;
    if (first_us) *first_us = s_clip.first;
    if (end_us) *end_us = s_clip.first ? s_clip.end : 0;
}
