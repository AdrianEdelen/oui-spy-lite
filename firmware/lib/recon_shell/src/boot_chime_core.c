/*
 * boot_chime_core.c - the boot chime's steps and notes, and the boot's timeline in words
 * (boot_chime_core.h): the same on the S3 as on the host.
 */
#include "boot_chime_core.h"

#include <stdarg.h>
#include <stdio.h>

const uint16_t boot_chime_ms[BOOT_CHIME_STEPS] = { 100, 60, 100, 60, 180 };

void boot_chime_notes(uint16_t piezo_hz, uint16_t hz[BOOT_CHIME_NOTES])
{
    hz[0] = (uint16_t)((piezo_hz * 4u + 3u) / 6u);
    hz[1] = (uint16_t)((piezo_hz * 5u + 3u) / 6u);
    hz[2] = piezo_hz;
}

uint32_t boot_chime_total_ms(void)
{
    uint32_t ms = 0;
    for (int i = 0; i < BOOT_CHIME_STEPS; ++i) ms += boot_chime_ms[i];
    return ms;
}

/* ------------------------------------------------------------ the timeline */
typedef struct {
    char *p;
    size_t n;   /* its room, the NUL included */
    int len;    /* what the whole line takes, whether it fits or not */
} line_t;

static void add(line_t *l, const char *fmt, ...)
{
    size_t at = (size_t)l->len < l->n ? (size_t)l->len : l->n;
    va_list a;
    va_start(a, fmt);
    int k = at < l->n ? vsnprintf(l->p + at, l->n - at, fmt, a) : vsnprintf(NULL, 0, fmt, a);
    va_end(a);
    if (k > 0) l->len += k;
}

/* microseconds as milliseconds, one decimal */
static void add_ms(line_t *l, int64_t us)
{
    if (us < 0) {
        add(l, "-");
        us = -us;
    }
    long long t = (long long)((us + 50) / 100);
    add(l, "%lld.%lld ms", t / 10, t % 10);
}

/* microseconds since power-up as seconds, two decimals */
static void add_s(line_t *l, int64_t us)
{
    long long t = (long long)((us + 5000) / 10000);
    add(l, "%lld.%02lld s", t / 100, t % 100);
}

/* Where a sound or a buzz before the chime fell. */
static const char *when(const boot_times_t *t, int64_t at)
{
    if (!t->clip0) return "before the menu";
    if (at < t->clip0) return "before the clip";
    if (!t->clip1 || at < t->clip1) return "during the clip";
    return "between the clip and the menu";
}

int boot_report(char *out, size_t n, const boot_times_t *t)
{
    line_t l = { out, out ? n : 0, 0 };
    if (l.n) out[0] = 0;
    if (t->clip0) {
        add(&l, "clip ");
        add_s(&l, t->clip0);
        add(&l, " to ");
        add_s(&l, t->clip1);
    } else {
        add(&l, "no clip");
    }
    if (t->ready) {
        add(&l, "; all started at ");
        add_s(&l, t->ready);
    } else {
        add(&l, t->menu1 ? "; not all started by the menu" : "; still starting");
    }
    if (t->phone) {
        add(&l, ", a phone in at ");
        add_s(&l, t->phone);
    } else {
        add(&l, ", no phone yet");
    }
    if (!t->menu1) {
        add(&l, "; menu not drawn yet");
        return l.len;
    }
    add(&l, "; menu drawn ");
    if (t->clip1) {
        add_ms(&l, t->menu1 - t->clip1);
        add(&l, " after the clip (began ");
        add_ms(&l, t->menu0 - t->clip1);
        add(&l, " after it)");
    } else {
        add(&l, "at ");
        add_s(&l, t->menu1);
        add(&l, " (in ");
        add_ms(&l, t->menu1 - t->menu0);
        add(&l, ")");
    }
    if (t->note) {
        add(&l, "; chime's first note ");
        add_ms(&l, t->note - t->menu1);
        add(&l, t->note_on ? " after the menu" : " after the menu (muted)");
    } else {
        add(&l, "; no chime note yet");
    }
    if (t->pulse) {
        add(&l, ", first pulse ");
        add_ms(&l, t->pulse - t->menu1);
        add(&l, " after it");
    } else {
        add(&l, ", no pulse (VIBRATE OFF)");
    }
    int sounded = t->first_note && t->first_note < t->menu1;
    int buzzed = t->first_motor && t->first_motor < t->menu1;
    if (!sounded && !buzzed) add(&l, "; nothing from the piezo or the motor before the chime");
    if (sounded) {
        add(&l, "; a note sounded at ");
        add_s(&l, t->first_note);
        add(&l, ", %s", when(t, t->first_note));
    }
    if (buzzed) {
        add(&l, "; the motor ran at ");
        add_s(&l, t->first_motor);
        add(&l, ", %s", when(t, t->first_motor));
    }
    if (t->pin < 0) {
        add(&l, "; GPIO41 not read");
    } else {
        static const char *const k_pull[] = { "no pull", "pulled up", "pulled down", "pulled up and down" };
        add(&l, "; GPIO41 at the shell's first look: %s, %s", t->pin ? "high" : "low", k_pull[t->pin_pull & 3]);
    }
    return l.len;
}
