/**
 * button_core.h - the Recon's two buttons, a look at a time (shell.cpp, "Input"): what each look at
 * a button means. Plain C, no hardware, tested on the host (test/host/button_core_test.cpp).
 *
 *   a press      BTN_SHORT once it is let go and no second press came within BTN_DOUBLE_MS: held
 *                back, so a double is never also a press (both buttons); a press that comes later
 *                lets it go at once, a press of its own (however slow the loop's passes)
 *   twice        BTN_DOUBLE as the second press is let go, and nothing for the first
 *   held         BTN_LONG at BTN_HOLD_MS; a press and then a hold: that press first, then the hold
 *   the other    one button's held-back press goes at once when the other is pressed (btn_pair)
 *   spent        a press that did something else (a chord, the screen woken): nothing more from it,
 *                nor from a press held back (btn_spend)
 *
 * Looked at every BTN_LOOK_MS whatever the loop is doing: a sampler of its own (shell.cpp's esp_timer)
 * keeps each change of level with its time (btn_log_put), and each loop pass takes the looks due since
 * the last, BTN_LOOK_MS apart, at the levels they had then (btn_looks). Looked at once a pass instead,
 * a press shorter than a pass was lost, and a double with it: a running mode's delay(100) held every
 * screen to ~7 passes a second.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BTN_DEBOUNCE_MS 20                 /* an edge counts once the level has held this long */
#define BTN_HOLD_MS     500                /* a press this long is a hold: a list or the map zooms */
#define BTN_DOUBLE_MS   320                /* a second press this soon after the first: a double */
#define BTN_LOOK_MS     5                  /* a look at the buttons this often, however long the passes */
#define BTN_LOG_N       64                 /* a button's changes of level kept for the looks */
#define BTN_CATCH_MS    3000               /* a pass later than this: the looks of the last this only */

typedef enum { BTN_NONE, BTN_SHORT, BTN_LONG, BTN_DOUBLE } button_event_t;

typedef struct {
    bool raw, down, long_fired;
    uint32_t t_change, t_down;
    uint32_t t_up;            /* a press ended here (has_up): one within BTN_DOUBLE_MS of it is the second of a double */
    bool has_up;
    bool second;              /* this press is that second one */
    bool pending;             /* a press held back for BTN_DOUBLE_MS */
    bool absorbed;            /* a held-back press this one followed: delivered if this one turns into a hold */
    bool spent;               /* nothing more from this press (a chord, the screen woken) */
} btn_state_t;

/* One look at the button at now (ms, any start, wrapping): raw, whether it reads down now. */
button_event_t btn_step(btn_state_t *b, bool raw, uint32_t now);

/* After both buttons' looks in a pass: a press one of them holds back goes now that the other is
 * down (it is not a double's first press), as *et or *eb if that one had nothing this pass. */
void btn_pair(btn_state_t *top, btn_state_t *bot, button_event_t *et, button_event_t *eb);

/* This press does nothing more, nor one held back (a chord, the screen woken). */
void btn_spend(btn_state_t *b);

/* A button's changes of level as the sampler saw them, each with its time, for the looks a pass takes
 * later: the sampler (another task) puts, the loop reads. w is written last, after the change it
 * counts (single writer, single reader). */
typedef struct {
    uint32_t t[BTN_LOG_N];
    bool v[BTN_LOG_N];
    volatile uint32_t w;      /* changes put (the sampler's) */
    bool last;                /* the level last put (the sampler's) */
    uint32_t r;               /* changes read (the looks') */
    bool lvl;                 /* the level as of the last look (the looks') */
} btn_log_t;

/* The sampler: the button down or not at now; a change from the last is kept. */
void btn_log_put(btn_log_t *l, bool down, uint32_t now);

/* The level at t, a look's (t no earlier than the last asked): the changes up to t read. More than
 * BTN_LOG_N changes unread: the oldest are gone, the looks go on from the oldest kept. */
bool btn_log_at(btn_log_t *l, uint32_t t);

/* Events a pass's looks made, handed on one a pass, the oldest first. */
typedef struct {
    button_event_t e[8];
    uint8_t n;
} btn_queue_t;

/* Whether button i (0 the top one, 1 the bottom one) was down at t. */
typedef bool (*btn_level_t)(int i, uint32_t t, void *ctx);

/* A pass's looks at both buttons: from *t_look on, BTN_LOOK_MS apart, up to now (the last BTN_CATCH_MS
 * only), each as a look then would have seen it (btn_step on each at level(i, t), then btn_pair), so a
 * press is what the finger did however long the passes. Each look's events queue (q[0] the top one's,
 * q[1] the bottom one's); *et and *eb the oldest of each, BTN_NONE if none. *t_look moves on. */
void btn_looks(btn_state_t *top, btn_state_t *bot, btn_level_t level, void *ctx, uint32_t *t_look,
               uint32_t now, btn_queue_t q[2], button_event_t *et, button_event_t *eb);

#ifdef __cplusplus
}
#endif
