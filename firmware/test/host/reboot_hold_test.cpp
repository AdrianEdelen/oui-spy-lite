// reboot_hold_test: USR1 held 5 s restarts the Recon (lib/recon_shell/src/reboot_hold_core.c), looked
// at every 50 ms as shell.cpp's timer does (and now and then late). A press of 5 s restarts as it is
// let go, or 3 s after if still held, never sooner and only once; any shorter press does nothing; the
// countdown says 3, 2, 1 from 2 s; a button down since power-on (jammed) never restarts; a press that
// keyed TALK never counts, even once TALK lets go of it, and the next press does; millis() wrapping
// mid-press changes nothing.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

#include "reboot_hold_core.h"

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

struct run_t {
    reboot_hold_t h;
    uint32_t now;
    int fires, restarts;
    uint32_t fire_at, restart_at;
    int8_t left, most_left;
};

static void init(run_t *r, uint32_t start)
{
    *r = run_t{};
    r->now = start;
    r->left = -1;
    r->most_left = -1;
}

// ms of looks at the button (each 50 ms, or late with jitter), down or up, TALK keying it or not
static void look(run_t *r, uint32_t ms, int down, int keyed = 0, bool jitter = false)
{
    uint32_t end = r->now + ms;
    while ((int32_t)(end - r->now) > 0) {
        r->now += 50 + (jitter && rand() % 6 == 0 ? (uint32_t)(rand() % 120) : 0);
        int8_t l;
        int k = reboot_hold_step(&r->h, r->now, down, keyed, &l);
        r->left = l;
        if (l > r->most_left) r->most_left = l;
        if (k == RH_FIRE) { r->fires++; r->fire_at = r->now; }
        if (k == RH_RESTART && !r->restarts) { r->restarts++; r->restart_at = r->now; }
    }
}

// a press of held ms after the button was seen up, then let go: restarts only from 5 s
static void presses()
{
    for (uint32_t held = 100; held <= 9000; held += 100) {
        run_t r;
        init(&r, 1000);
        look(&r, 300, 0);
        uint32_t t0 = r.now;
        look(&r, held, 1);
        bool fired = r.fires == 1;
        /* first seen at the look after it went down: held 50 ms less as the timer sees it */
        CHECKF(fired == (held - 50 >= REBOOT_HOLD_MS), "held %u ms: fired %d", (unsigned)held, r.fires);
        if (fired) CHECKF(r.fire_at - t0 >= REBOOT_HOLD_MS && r.fire_at - t0 <= REBOOT_HOLD_MS + 100,
                          "held %u ms: fired at %u", (unsigned)held, (unsigned)(r.fire_at - t0));
        /* still held after it fired: the restart 3 s after it, not before */
        if (fired && held - (r.fire_at - t0) >= REBOOT_HOLD_LATE_MS)
            CHECKF(r.restarts == 1 && r.restart_at - r.fire_at >= REBOOT_HOLD_LATE_MS, "held %u ms: late restart",
                   (unsigned)held);
        else
            CHECKF(r.restarts == 0, "held %u ms: restarted while held, %u ms after firing", (unsigned)held,
                   (unsigned)(r.now - r.fire_at));
        look(&r, 200, 0);                             /* let go */
        CHECKF(r.restarts == (fired ? 1 : 0), "held %u ms, let go: restarts %d", (unsigned)held, r.restarts);
        CHECKF(r.fires == (fired ? 1 : 0), "held %u ms: fired %d times", (unsigned)held, r.fires);
        if (!fired) CHECKF(r.left == -1, "held %u ms, let go: the countdown stays (%d)", (unsigned)held, r.left);
    }
}

// the countdown: none before 2 s, 3 at 2 s, 2 at 3 s, 1 at 4 s, 0 once fired
static void countdown()
{
    run_t r;
    init(&r, 5000);
    look(&r, 100, 0);
    int8_t at[100] = {};
    for (int i = 0; i < 100; ++i) {
        look(&r, 50, 1);
        at[i] = r.left;                               /* at (i + 1) x 50 ms held */
    }
    for (int i = 0; i < 100; ++i) {
        uint32_t held = (uint32_t)(i + 1) * 50 - 50;  /* the first look down starts the press */
        int8_t want = held >= 5000 ? 0 : held >= 4000 ? 1 : held >= 3000 ? 2 : held >= 2000 ? 3 : -1;
        if (at[i] != want) {
            CHECKF(false, "held %u ms: the countdown %d, want %d", (unsigned)held, at[i], want);
            break;
        }
    }
    checks++;
}

// down from power-on (jammed, or held through a restart): never fires, however long; once let go and
// pressed again, it counts
static void jammed()
{
    run_t r;
    init(&r, 0);
    look(&r, 60000, 1);
    CHECKF(r.fires == 0 && r.restarts == 0 && r.most_left == -1, "jammed: fired %d, countdown %d", r.fires,
           r.most_left);
    look(&r, 100, 0);
    look(&r, 5200, 1);
    CHECKF(r.fires == 1, "let go and pressed again: fired %d", r.fires);
}

// TALK keyed on the button: that press never counts, even after TALK lets go of it while it is held;
// the next press does
static void talk()
{
    run_t r;
    init(&r, 300);
    look(&r, 100, 0);
    look(&r, 100, 1, 0);                             /* the first looks before TALK keys */
    look(&r, 20000, 1, 1);                           /* a long over */
    look(&r, 8000, 1, 0);                            /* the over ended (refused, or the app's), still held */
    CHECKF(r.fires == 0 && r.restarts == 0, "push to talk: fired %d, restarted %d", r.fires, r.restarts);
    CHECKF(r.left == -1, "push to talk: a countdown %d", r.left);
    look(&r, 100, 0);
    look(&r, 5200, 1, 0);
    CHECKF(r.fires == 1, "after the over, a press of 5 s: fired %d", r.fires);
    /* keyed late in a press (TALK opened under the finger): from then on the press is TALK's */
    run_t q;
    init(&q, 300);
    look(&q, 100, 0);
    look(&q, 3000, 1, 0);
    look(&q, 4000, 1, 1);
    CHECKF(q.fires == 0, "keyed 3 s in: fired %d", q.fires);
}

// millis() wrapping during the press; t0 landing on 0
static void wrap()
{
    for (uint32_t start : { 0xFFFFFFFFu - 2500u, 0xFFFFFFFFu - 49u, 0u - 50u }) {
        run_t r;
        init(&r, start);
        look(&r, 100, 0);
        uint32_t t0 = r.now;
        look(&r, 5300, 1);
        CHECKF(r.fires == 1 && r.fire_at - t0 >= REBOOT_HOLD_MS && r.fire_at - t0 <= REBOOT_HOLD_MS + 100,
               "from %u: fired %d at %u", (unsigned)start, r.fires, (unsigned)(r.fire_at - t0));
        look(&r, 100, 0);
        CHECKF(r.restarts == 1, "from %u: restarts %d", (unsigned)start, r.restarts);
    }
}

// late looks (the esp_timer task busy, a look up to 170 ms apart): never sooner than 5 s after the
// first look that saw it down, and no later than the first look past that
static void late()
{
    srand(1208);
    for (int k = 0; k < 500; ++k) {
        run_t r;
        init(&r, (uint32_t)rand());
        look(&r, 200, 0, 0, true);
        look(&r, 5600, 1, 0, true);
        uint32_t t0 = r.h.t0;                         /* the first look down */
        CHECKF(r.fires == 1 && r.fire_at - t0 >= REBOOT_HOLD_MS && r.fire_at - t0 < REBOOT_HOLD_MS + 170,
               "run %d: fired %d at %u", k, r.fires, (unsigned)(r.fire_at - t0));
        look(&r, 300, 0, 0, true);
        CHECKF(r.restarts == 1, "run %d: restarts %d", k, r.restarts);
        if (fails > 20) break;
    }
}

int main()
{
    presses();
    countdown();
    jammed();
    talk();
    wrap();
    late();
    printf("%d checks, %d failed (presses of 0.1-9 s, the countdown, a jammed button, push to talk, millis wrapping)\n",
           checks, fails);
    return fails ? 1 : 0;
}
