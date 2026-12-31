// boot_chime_test: the Recon's power-up sound and buzz (lib/recon_shell/src/boot_chime_core.c). The
// chime: three notes rising, a major triad (4:5:6) whose last, held, is on the piezo's resonance, about
// half a second; the motor on with each note and off between, each pulse whole and each gap long
// enough to feel. The boot's timeline in words: the clip, what was started behind it and the phone, the menu's draw after it, the chime's first
// note and pulse after the menu, muted and VIBRATE OFF said as such, a note or a buzz before the chime
// caught and placed (before, during or after the clip), GPIO41 as the shell found it, and the line
// whole or cut short safely in any room.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>

#include "boot_chime_core.h"
#include "feedback_core.h"   /* FB_ALERT_*: the chime's pulses are a notice's */

static int fails = 0, checks = 0;
#define CHECKF(c, ...)                                              \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c);      \
            printf(__VA_ARGS__);                                    \
            printf("\n");                                           \
        }                                                           \
    } while (0)

// the boot chime: its steps (the notes' times are the motor's), and its notes for a piezo at any
// resonance the boards might have
static void chime()
{
    CHECKF(BOOT_CHIME_STEPS == 2 * BOOT_CHIME_NOTES - 1, "%d steps for %d notes", BOOT_CHIME_STEPS, BOOT_CHIME_NOTES);
    int total = 0, on = 0, longest = 0;
    for (int i = 0; i < BOOT_CHIME_STEPS; ++i) {
        int ms = boot_chime_ms[i];
        total += ms;
        if (i % 2) {
            CHECKF(ms >= 60 && ms <= 100, "gap %d: %d ms (the motor must stop between, the tune not break)", i / 2, ms);
            continue;
        }
        on += ms;
        CHECKF(ms >= FB_ALERT_MIN_MS && ms <= FB_ALERT_MAX_MS, "note %d: %d ms, a whole pulse", i / 2, ms);
        if (i + 1 < BOOT_CHIME_STEPS) CHECKF(ms < boot_chime_ms[BOOT_CHIME_STEPS - 1], "note %d not over the held last", i / 2);
        if (ms > longest) longest = ms;
    }
    CHECKF(longest == boot_chime_ms[BOOT_CHIME_STEPS - 1], "the last note the longest, held");
    CHECKF(total >= 450 && total <= 550, "about half a second: %d ms", total);
    CHECKF(boot_chime_total_ms() == (uint32_t)total, "its length %u, the steps add to %d", (unsigned)boot_chime_total_ms(),
           total);
    CHECKF(on <= FB_ALERT_ON_MAX_MS, "on %d ms in all", on);
    /* 3.2 to 4.8 kHz: wherever a part's resonance is, the notes in its band and in tune */
    for (uint16_t r : { 3200, 3600, 4000, 4096, 4400, 4800 }) {
        uint16_t hz[BOOT_CHIME_NOTES];
        boot_chime_notes(r, hz);
        CHECKF(hz[BOOT_CHIME_NOTES - 1] == r, "%u: ends on the resonance (%u)", (unsigned)r, (unsigned)hz[2]);
        for (int i = 1; i < BOOT_CHIME_NOTES; ++i) CHECKF(hz[i] > hz[i - 1], "%u: rising at note %d", (unsigned)r, i);
        /* a major triad, 4:5:6, each note within a hundredth of a semitone of it */
        static const double k_ratio[BOOT_CHIME_NOTES] = { 4.0 / 6.0, 5.0 / 6.0, 1.0 };
        for (int i = 0; i < BOOT_CHIME_NOTES; ++i) {
            double want = r * k_ratio[i], got = hz[i];
            CHECKF(got / want > 0.99942 && got / want < 1.00058, "%u: note %d %u Hz, want %.1f", (unsigned)r, i,
                   (unsigned)hz[i], want);
        }
        CHECKF(hz[0] * 3 >= r * 2 - 3 && hz[0] * 3 <= r * 2 + 3, "%u: the root a fifth under it", (unsigned)r);
    }
    uint16_t hz[BOOT_CHIME_NOTES];
    boot_chime_notes(4000, hz);
    CHECKF(hz[0] == 2667 && hz[1] == 3333 && hz[2] == 4000, "the Recon's: %u %u %u", (unsigned)hz[0], (unsigned)hz[1],
           (unsigned)hz[2]);
}

// a boot as the Recon has it: the clip from 0.61 s for 3.7 s, the menu drawn after it, the chime at once
static boot_times_t usual()
{
    boot_times_t t = {};
    t.clip0 = 612300;
    t.clip1 = 4312800;
    t.ready = 2961000;       /* the start's work behind it */
    t.phone = 2404000;
    t.menu0 = 4314000;       /* 1.2 ms after the clip */
    t.menu1 = 4337900;       /* 25.1 ms after it */
    t.pulse = 4337950;       /* 0.05 ms after the menu */
    t.note = 4338020;        /* 0.12 ms after the menu */
    t.note_on = 1;
    t.first_note = t.note;   /* nothing before the chime */
    t.first_motor = t.pulse;
    t.pin = 0;
    t.pin_pull = 0;
    return t;
}

static std::string say(const boot_times_t &t)
{
    char b[512];
    int n = boot_report(b, sizeof b, &t);
    CHECKF(n == (int)strlen(b), "its length %d, the line %zu", n, strlen(b));
    return b;
}

static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }

// the timeline in words
static void report()
{
    boot_times_t t = usual();
    std::string s = say(t);
    printf("  %s\n", s.c_str());
    CHECKF(has(s, "clip 0.61 s to 4.31 s"), "the clip: %s", s.c_str());
    CHECKF(has(s, "; all started at 2.96 s, a phone in at 2.40 s;"), "behind the clip: %s", s.c_str());
    CHECKF(has(s, "menu drawn 25.1 ms after the clip (began 1.2 ms after it)"), "the menu: %s", s.c_str());
    CHECKF(has(s, "chime's first note 0.1 ms after the menu,"), "the note: %s", s.c_str());
    CHECKF(has(s, "first pulse 0.1 ms after it"), "the pulse: %s", s.c_str());   /* 0.05 rounds up */
    CHECKF(has(s, "nothing from the piezo or the motor before the chime"), "quiet: %s", s.c_str());
    CHECKF(has(s, "GPIO41 at the shell's first look: low, no pull"), "the pin: %s", s.c_str());
    CHECKF(!has(s, "muted") && !has(s, "VIBRATE OFF") && !has(s, "sounded at") && !has(s, "ran at"), "%s", s.c_str());

    /* muted, VIBRATE OFF: said; nothing heard or felt, still quiet before the chime */
    t = usual();
    t.note_on = 0;
    t.first_note = 0;
    t.pulse = 0;
    t.first_motor = 0;
    s = say(t);
    CHECKF(has(s, "after the menu (muted)") && has(s, "no pulse (VIBRATE OFF)"), "muted, OFF: %s", s.c_str());
    CHECKF(has(s, "nothing from the piezo or the motor before the chime"), "muted: %s", s.c_str());

    /* a note during the clip, the motor before it: both caught and placed */
    t = usual();
    t.first_note = 2000000;
    t.first_motor = 300000;
    s = say(t);
    CHECKF(has(s, "a note sounded at 2.00 s, during the clip"), "a note in the clip: %s", s.c_str());
    CHECKF(has(s, "the motor ran at 0.30 s, before the clip"), "the motor before it: %s", s.c_str());
    CHECKF(!has(s, "nothing from"), "%s", s.c_str());
    /* ... between the clip's end and the menu */
    t = usual();
    t.first_motor = 4313000;
    s = say(t);
    CHECKF(has(s, "the motor ran at 4.31 s, between the clip and the menu") && !has(s, "a note sounded"), "%s",
           s.c_str());
    /* the chime's own, at the menu or after it, are not before it */
    t = usual();
    t.first_note = t.menu1;
    t.first_motor = t.menu1 + 1;
    s = say(t);
    CHECKF(has(s, "nothing from the piezo or the motor before the chime"), "at the menu: %s", s.c_str());

    /* no clip (no room to play it): the menu when it came */
    t = usual();
    t.clip0 = t.clip1 = 0;
    t.first_note = 100000;
    s = say(t);
    CHECKF(has(s, "no clip; all started at 2.96 s, a phone in at 2.40 s; menu drawn at 4.34 s (in 23.9 ms)"), "no clip: %s",
           s.c_str());
    CHECKF(has(s, "a note sounded at 0.10 s, before the menu"), "no clip, a note: %s", s.c_str());

    /* no phone by the menu; the menu up with something of the start still under way */
    t = usual();
    t.phone = 0;
    CHECKF(has(say(t), "; all started at 2.96 s, no phone yet; menu drawn"), "no phone");
    t.ready = 0;
    CHECKF(has(say(t), "; not all started by the menu, no phone yet; menu drawn"), "late");

    /* asked before the menu: says so and stops there */
    t = usual();
    t.menu0 = t.menu1 = t.note = t.pulse = 0;
    s = say(t);
    CHECKF(has(s, "menu not drawn yet") && !has(s, "chime"), "early: %s", s.c_str());
    t.ready = t.phone = 0;
    CHECKF(has(say(t), "; still starting, no phone yet; menu not drawn yet"), "earlier");
    /* the chime's note not written yet */
    t = usual();
    t.note = 0;
    s = say(t);
    CHECKF(has(s, "no chime note yet"), "%s", s.c_str());

    /* the pin: high, its pulls, not read */
    t = usual();
    t.pin = 1;
    t.pin_pull = 1;
    CHECKF(has(say(t), ": high, pulled up"), "pulled up");
    t.pin_pull = 2;
    CHECKF(has(say(t), ": high, pulled down"), "pulled down");
    t.pin_pull = 3;
    CHECKF(has(say(t), ": high, pulled up and down"), "both");
    t.pin = -1;
    CHECKF(has(say(t), "GPIO41 not read"), "not read");

    /* a note before the menu by a hair: before the chime */
    t = usual();
    t.first_note = t.menu1 - 1;
    CHECKF(has(say(t), "a note sounded at 4.34 s, between the clip and the menu"), "a hair early");
}

// any room: never past it, always ended, the same start as the whole line, the same length said
static void room()
{
    boot_times_t t = usual();
    t.first_note = 2000000;
    t.first_motor = 300000;
    char whole[512];
    int n = boot_report(whole, sizeof whole, &t);
    CHECKF(n > 100 && n < (int)sizeof whole, "the whole line %d", n);
    for (size_t cap = 0; cap <= (size_t)n + 2; ++cap) {
        char b[600];
        memset(b, 'x', sizeof b);
        int k = boot_report(b, cap, &t);
        bool ok = k == n;
        if (cap) {
            size_t len = strnlen(b, cap);
            ok &= len < cap && len == (cap - 1 < (size_t)n ? cap - 1 : (size_t)n) && !strncmp(b, whole, len);
        }
        ok &= b[cap] == 'x';   /* nothing past the room */
        if (!ok) {
            CHECKF(false, "room %zu: %d, want %d", cap, k, n);
            break;
        }
    }
    checks++;
    CHECKF(boot_report(nullptr, 0, &t) == n, "no buffer: its length");
}

int main()
{
    chime();
    report();
    room();
    printf("%d checks, %d failed (the chime, %u ms; the boot's timeline in words)\n", checks, fails,
           (unsigned)boot_chime_total_ms());
    return fails ? 1 : 0;
}
