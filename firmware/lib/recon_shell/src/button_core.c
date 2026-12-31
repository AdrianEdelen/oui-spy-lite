/* button_core.c - the Recon's two buttons, a look at a time (button_core.h). */
#include "button_core.h"

button_event_t btn_step(btn_state_t *b, bool raw, uint32_t now)
{
    if (raw != b->raw) {
        b->raw = raw;
        b->t_change = now;
    }
    if (now - b->t_change >= BTN_DEBOUNCE_MS && raw != b->down) {
        b->down = raw;
        if (raw) {                                        /* pressed */
            /* too late to be a second: the one held back is a press of its own, now (its time ran
             * out in this same look, the pending check below not reached) */
            bool late = b->pending && now - b->t_up >= BTN_DOUBLE_MS;
            b->t_down = now;
            b->long_fired = false;
            b->second = b->has_up && !late && now - b->t_up < BTN_DOUBLE_MS;
            b->absorbed = b->pending && !late;
            b->pending = false;
            b->has_up = false;
            if (late) return BTN_SHORT;
        } else {                                          /* released */
            bool was_second = b->second;
            b->second = false;
            if (b->spent) {
                b->spent = b->absorbed = false;
                return BTN_NONE;
            }
            if (!b->long_fired) {
                b->absorbed = false;
                if (was_second) return BTN_DOUBLE;        /* the held-back first press goes with it */
                b->t_up = now;
                b->has_up = true;
                b->pending = true;                        /* held back: a second press may follow */
                return BTN_NONE;
            }
        }
    }
    if (b->pending && !b->down && now - b->t_up >= BTN_DOUBLE_MS) {   /* no second press: a press */
        b->pending = false;
        b->has_up = false;
        return BTN_SHORT;
    }
    if (b->down && !b->long_fired && !b->spent && now - b->t_down >= BTN_HOLD_MS) {
        if (b->absorbed) {                               /* a press, then a hold: the press first */
            b->absorbed = false;
            b->second = false;
            return BTN_SHORT;
        }
        b->long_fired = true;
        b->second = false;
        return BTN_LONG;
    }
    return BTN_NONE;
}

static void go_now(btn_state_t *held, const btn_state_t *other, button_event_t *e)
{
    if (!held->pending || !other->down) return;
    held->pending = false;
    held->has_up = false;
    if (*e == BTN_NONE) *e = BTN_SHORT;
}

void btn_pair(btn_state_t *top, btn_state_t *bot, button_event_t *et, button_event_t *eb)
{
    go_now(top, bot, et);
    go_now(bot, top, eb);
}

void btn_spend(btn_state_t *b)
{
    if (b->down) b->spent = true;
    b->pending = b->absorbed = b->second = false;
    b->has_up = false;
}

void btn_log_put(btn_log_t *l, bool down, uint32_t now)
{
    if (down == l->last) return;
    uint32_t w = l->w;
    l->t[w % BTN_LOG_N] = now;
    l->v[w % BTN_LOG_N] = down;
    __sync_synchronize();                              /* the change in place before it is counted */
    l->w = w + 1;
    l->last = down;
}

bool btn_log_at(btn_log_t *l, uint32_t t)
{
    uint32_t w = l->w;
    __sync_synchronize();                              /* counted: its change is there */
    if (w - l->r > BTN_LOG_N) l->r = w - BTN_LOG_N;    /* overwritten: from the oldest kept */
    while (l->r != w && (int32_t)(t - l->t[l->r % BTN_LOG_N]) >= 0) {
        l->lvl = l->v[l->r % BTN_LOG_N];
        l->r++;
    }
    return l->lvl;
}

static void q_put(btn_queue_t *q, button_event_t e)
{
    if (e == BTN_NONE) return;
    if (q->n == sizeof q->e / sizeof q->e[0]) {        /* full (never, at one a pass): the oldest goes */
        for (int i = 1; i < q->n; ++i) q->e[i - 1] = q->e[i];
        q->n--;
    }
    q->e[q->n++] = e;
}

static button_event_t q_take(btn_queue_t *q)
{
    if (!q->n) return BTN_NONE;
    button_event_t e = q->e[0];
    for (int i = 1; i < q->n; ++i) q->e[i - 1] = q->e[i];
    q->n--;
    return e;
}

void btn_looks(btn_state_t *top, btn_state_t *bot, btn_level_t level, void *ctx, uint32_t *t_look,
               uint32_t now, btn_queue_t q[2], button_event_t *et, button_event_t *eb)
{
    uint32_t t = *t_look;
    if ((int32_t)(now - t) > BTN_CATCH_MS) t = now - BTN_CATCH_MS;
    while ((int32_t)(now - t) >= BTN_LOOK_MS) {
        t += BTN_LOOK_MS;
        button_event_t a = btn_step(top, level(0, t, ctx), t);
        button_event_t b = btn_step(bot, level(1, t, ctx), t);
        btn_pair(top, bot, &a, &b);
        q_put(&q[0], a);
        q_put(&q[1], b);
    }
    *t_look = t;
    *et = q_take(&q[0]);
    *eb = q_take(&q[1]);
}
