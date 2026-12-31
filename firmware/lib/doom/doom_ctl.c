/* doom_ctl.c - the Recon's tilt, buttons and glass as DOOM's controls (doom_ctl.h). */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_ctl.h"

#include <math.h>
#include <string.h>

#define DEG 57.29578f

/* ------------------------------------------------------------- the tilt */

void doom_up_step(float up[3], const float a[3], const float w[3], float dt)
{
    const float n = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
    if (up[0] == 0 && up[1] == 0 && up[2] == 0) {
        for (int i = 0; i < 3; ++i) up[i] = a[i];
        return;
    }
    /* up stays where it is while the Recon turns by w: seen from the Recon it turns by -w */
    const float k = dt / DEG, x = up[0], y = up[1], z = up[2];
    up[0] = x + k * (y * w[2] - z * w[1]);
    up[1] = y + k * (z * w[0] - x * w[2]);
    up[2] = z + k * (x * w[1] - y * w[0]);
    /* and toward what the accelerometer says, over a second or so: a hand's shake comes to nothing in that
     * time, as long as both its ways count the same (trusted less where it adds to gravity than where it
     * takes from it, it pulled up 6 degrees off). A knock or a fall says nothing. */
    if (n < 0.25f || n > 4.0f) return;
    for (int i = 0; i < 3; ++i) up[i] += 1.2f * dt * (a[i] - up[i]);
}

static float wrapped(float deg) { return deg > 180 ? deg - 360 : deg < -180 ? deg + 360 : deg; }

/* The two angles, degrees. roll: the left edge down, +, as far as that edge is off level. pitch: 0 upright, 90 on
 * its back. Returns how much the second one means: 1, down to 0 held on its side; -1: no sensor, or falling. */
static float angles(const doom_tilt_t *t, const float up[3], float *roll, float *pitch)
{
    const float n = sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
    *roll = *pitch = 0;
    if (n < 0.3f) return -1;
    /* the screen's up is the sensor's -x, out of the screen its -z; so the screen's right is its -y */
    const float way = t->flipped ? 1 : -1;
    float side = way * up[1] / n;
    const float high = way * up[0] / n, face = -up[2] / n;
    side = side > 1 ? 1 : side < -1 ? -1 : side;
    *roll = asinf(side) * DEG;
    *pitch = high == 0 && face == 0 ? 0 : atan2f(face, high) * DEG;
    return sqrtf(high * high + face * face);
}

void doom_tilt_centre(doom_tilt_t *t, const float up[3])
{
    float roll, pitch;
    const float own = t->pos == DOOM_ON_BACK ? 90 : 0, sure = angles(t, up, &roll, &pitch);
    t->roll0 = 0;
    t->pitch0 = own;
    if (sure < 0) return;
    if (fabsf(roll) <= DOOM_NEAR_ROLL_DEG) t->roll0 = roll;
    if (sure > 0.5f && fabsf(wrapped(pitch - own)) <= DOOM_NEAR_DEG) t->pitch0 = pitch;
}

/* Degrees off the middle as -256 .. 256: nothing in the dead zone, all of it at `full`, the curve between. most:
 * 0 .. 1, how much of that counts. */
static int16_t level(float deg, float dead, float full, float curve, float top, float most)
{
    float a = (fabsf(deg) - dead) / (full > dead + 1 ? full - dead : 1);
    if (!(a > 0)) return 0;
    if (a > 1) a = 1;
    const int v = (int)(powf(a, curve) * most * top * 2.56f + 0.5f);
    return (int16_t)(deg < 0 ? -v : v);
}

void doom_tilt_sense(doom_nums_t *k, int sense)
{
    const float f = 1 + (sense - 5) * (sense < 5 ? 0.08f : 0.12f);             /* 0.6 .. 1.48 */
    k->turn = k->dead + (k->turn - k->dead) / f;
    k->walk = k->dead + (k->walk - k->dead) / f;
}

static float between(float x, float a, float b) { return x <= a ? 0 : x >= b ? 1 : (x - a) / (b - a); }

void doom_tilt_read(const doom_tilt_t *t, const doom_nums_t *k, const float up[3], int16_t *turn, int16_t *walk, float deg[2])
{
    float roll, pitch;
    const float sure = angles(t, up, &roll, &pitch);
    const float dr = sure < 0 ? 0 : t->roll0 - roll, dp = sure < 0 ? 0 : wrapped(pitch - t->pitch0);
    if (deg) deg[0] = dr, deg[1] = dp;
    *turn = level(dr, k->dead, k->turn, k->turnCurve, k->turnTop, 1);
    *walk = level(dp, k->dead, k->walk, k->walkCurve, k->walkTop, between(sure, 0.3f, 0.6f) * between(180 - fabsf(dp), 15, 60));
}

/* ------------------------------------------------- the writers: the timer's looks, the touch task's */

static bool put(doom_log_t *l, uint32_t t, int x, int y)
{
    const uint8_t at = l->put;
    if ((uint8_t)(at - __atomic_load_n(&l->got, __ATOMIC_ACQUIRE)) >= DOOM_LOG) return false;
    doom_mark_t *m = &l->m[at % DOOM_LOG];
    m->t = t;
    m->x = (int16_t)x;
    m->y = (int16_t)y;
    __atomic_store_n(&l->put, (uint8_t)(at + 1), __ATOMIC_RELEASE);
    return true;
}

void doom_in_fresh(doom_inputs_t *in, bool top, bool bot, bool finger, uint32_t now)
{
    in->b[0].down = top;
    in->b[1].down = bot;
    in->b[0].t = in->b[1].t = now - DOOM_BOUNCE_MS;
    in->was = in->told = (uint8_t)(top | bot << 1);
    in->on = in->landed = false;
    in->wait = finger;
    in->pressAt = in->press.put;
    in->fingerAt = in->finger.put;
    __atomic_store_n(&in->round, (uint8_t)(in->round + 1), __ATOMIC_RELEASE);
}

void doom_in_look(doom_inputs_t *in, bool top, bool bot, uint32_t now)
{
    const bool is[2] = { top, bot };
    for (int i = 0; i < 2; ++i)                         /* a change counts the moment it is seen, its bounce does not */
        if (is[i] != in->b[i].down && now - in->b[i].t >= DOOM_BOUNCE_MS) {
            in->b[i].down = is[i];
            in->b[i].t = now;
        }
    const uint8_t v = (uint8_t)(in->b[0].down | in->b[1].down << 1);
    if (v != in->told && put(&in->press, now, 0, v)) in->told = v;
}

void doom_in_finger(doom_inputs_t *in, bool down, bool sure, int x, int y, uint32_t now)
{
    if (in->wait) {                                     /* on the glass since before it was the game's */
        if (!down) in->wait = false;
        return;
    }
    if (down && !sure) {
        in->landed = true;
        in->x = (int16_t)x;
        in->y = (int16_t)y;
    } else if (down) {
        const int dx = x - in->x, dy = y - in->y;
        if (in->on && dx > -2 && dx < 2 && dy > -2 && dy < 2) return;
        if (!put(&in->finger, now, x, y)) return;
        in->on = true;
        in->landed = false;
        in->x = (int16_t)x;
        in->y = (int16_t)y;
    } else {
        if (in->landed && put(&in->finger, now, in->x, in->y)) {       /* a tap so short that it was seen once */
            in->on = true;
            in->landed = false;
        }
        if (in->on && put(&in->finger, now, -1, -1)) in->on = false;
    }
}

/* -------------------------------------------------------- the reader: the game's task */

/* Full: more may have happened than it holds, and what is down now comes with the writer's next look. */
static bool full(const doom_log_t *l) { return (uint8_t)(__atomic_load_n(&l->put, __ATOMIC_ACQUIRE) - l->got) >= DOOM_LOG; }

static bool take(doom_log_t *l, doom_mark_t *m)
{
    const uint8_t at = l->got;
    if (at == __atomic_load_n(&l->put, __ATOMIC_ACQUIRE)) return false;
    *m = l->m[at % DOOM_LOG];
    __atomic_store_n(&l->got, (uint8_t)(at + 1), __ATOMIC_RELEASE);
    return true;
}

/* From t to now, ms; 0 when t is the later one (the writers go on while this reads). */
static uint32_t since(uint32_t t, uint32_t now) { return (int32_t)(now - t) > 0 ? now - t : 0; }

static bool in_menu(int place) { return place == DOOM_AT_MENU || place == DOOM_AT_SLIDER || place == DOOM_AT_GRID; }
static bool in_play(int place) { return place == DOOM_AT_PLAY || place == DOOM_AT_KEYS; }

static void spend(doom_hands_t *h)
{
    h->b[0].spent = h->b[1].spent = h->f.spent = true;
    h->once = h->second = false;
}

/* The way out, for USR1 (0) or a finger (1) down for so long: back one, and held on out of DOOM. */
enum { OUT_BUTTON, OUT_FINGER };
static void out(doom_hands_t *h, int i, uint32_t ms, doom_pad_t *p)
{
    if (!h->out[i].may || h->place == DOOM_AT_NOWHERE) return;
    if (!h->out[i].stage && ms >= DOOM_OUT_MS) {
        h->out[i].stage = 1;
        if (i == OUT_BUTTON) h->b[0].spent = true;
        else h->f.spent = true;
        if (h->place == DOOM_AT_ASK) p->no++;
        else p->home++;
        p->strafe = false;
    }
    if (h->out[i].stage == 1 && ms >= DOOM_EXIT_MS) {
        h->out[i].stage = 2;
        p->leave = true;
    }
}

static void pressed(doom_hands_t *h, int i, uint32_t t, doom_pad_t *p)
{
    h->b[i].down = true;
    h->b[i].spent = h->b[i].held = h->b[i].goes = false;
    h->b[i].t = t;
    if (i == 0) {
        h->out[OUT_BUTTON].may = !(h->sides && in_play(h->place));    /* (Quake 2 in play: held, a crouch) */
        h->out[OUT_BUTTON].stage = 0;
        h->out[OUT_BUTTON].t = t;
    }
    switch (h->place) {
    case DOOM_AT_PLAY:
    case DOOM_AT_KEYS:
        if (i == 0) p->use++;
        else p->fire = true;
        break;
    case DOOM_AT_MENU:
    case DOOM_AT_SLIDER:
    case DOOM_AT_GRID:
        break;
    case DOOM_AT_ASK:                                   /* (USR1 says yes as it is let go: held on it goes out) */
        if (i == 1) p->no++, h->b[1].spent = true;
        break;
    case DOOM_AT_TITLE:
        if (i == 1) {                                   /* a second one may follow, and leave */
            h->second = h->once && since(h->onceT, t) < DOOM_TWICE_MS;
            if (h->once && !h->second) p->any++;
            h->once = false;
            break;
        }
        /* fall through */
    case DOOM_AT_DEAD:
    case DOOM_AT_BETWEEN:
        p->any++;
        if (i == 1) break;                              /* (held on, it asks whether to leave) */
        /* fall through */
    default:
        h->b[i].spent = true;
    }
}

static void released(doom_hands_t *h, int i, uint32_t t, doom_pad_t *p)
{
    const uint32_t held = since(h->b[i].t, t);
    h->b[i].down = false;
    if (i == 0) {
        out(h, OUT_BUTTON, since(h->out[OUT_BUTTON].t, t), p);  /* (a long tic: it went by unseen) */
        h->out[OUT_BUTTON].may = false;
    }
    if (h->b[i].spent) return;
    if (i == 0 && h->place == DOOM_AT_PLAY && held < DOOM_SIDE_MS) p->useTap = true;
    if (in_menu(h->place)) {
        if (h->b[i].held) return;
        if (held >= DOOM_HOLD_MS) p->pick++;
        else p->step = (int8_t)(p->step + (i == 0 ? -1 : 1));
    } else if (h->place == DOOM_AT_ASK) p->yes++;
    else if (h->place == DOOM_AT_TITLE) {
        if (h->second) p->leave = true;
        else if (held >= DOOM_HOLD_MS) p->any++;
        else h->once = true, h->onceT = t;
        h->second = false;
    }
}

static int size(int v) { return v < 0 ? -v : v; }

/* The finger is somewhere else at t, or lifted there: a swipe, once, as soon as it is far enough. */
static void moved(doom_hands_t *h, bool lift, uint32_t t, doom_pad_t *p)
{
    const int dx = h->f.x - h->f.x0, dy = h->f.y - h->f.y0, ax = size(dx), ay = size(dy);
    const bool tall = ay >= DOOM_TALL_PX && 2 * ay > 3 * ax;
    if (ax > DOOM_REST_PX || ay > DOOM_REST_PX) h->f.went = true;
    if (h->f.key || h->f.pans) return;                  /* (on the map's keys, on a map it moves: no swipe) */
    if (in_play(h->place)) {
        if (ax >= (lift ? DOOM_FLICK_PX : DOOM_SIDE_PX) && ax >= ay) p->weapon = (int8_t)(p->weapon + (dx > 0 ? 1 : -1));
        else if (!tall) return;
        else if (dy < 0) p->map++;
        else p->menu++;
    } else if (h->place == DOOM_AT_DEAD || h->place == DOOM_AT_BETWEEN) {
        if (!tall || dy < 0) return;
        p->menu++;
    } else if (in_menu(h->place)) {
        if (!h->f.bar) p->x = h->f.x, p->y = h->f.y;
        if (h->place == DOOM_AT_SLIDER || dx < DOOM_BACK_PX || ax < 2 * ay) return;
        if (h->place == DOOM_AT_GRID && since(h->f.t0, t) > DOOM_BACK_MS) return;
        p->back++;
        p->x = p->y = -1;
    } else return;
    h->f.spent = true;
    h->out[OUT_FINGER].may = false;
}

static void lifted(doom_hands_t *h, uint32_t t, doom_pad_t *p)
{
    h->f.on = false;
    out(h, OUT_FINGER, since(h->out[OUT_FINGER].t, t), p);
    h->out[OUT_FINGER].may = false;
    if (!h->f.spent) moved(h, h->f.y0 < DOOM_BAR_Y, t, p);       /* (a tap on the bar may slip a little) */
    if (h->f.spent) return;
    if (h->f.bar) {
        if (h->place != DOOM_AT_NOWHERE && h->place != DOOM_AT_ASK) p->news++;
    } else if (in_play(h->place)) {
        if (!h->f.key && (h->f.went || since(h->f.t0, t) >= (h->sides ? DOOM_REST_MS : DOOM_HOLD_MS))) return;     /* (held: a side step, not a tap) */
        p->tap++;
        p->x = h->f.x;
        p->y = h->f.y;
        p->key = h->f.key;
    } else if (h->place == DOOM_AT_TITLE || h->place == DOOM_AT_DEAD || h->place == DOOM_AT_BETWEEN) p->any++;
    else if ((h->place == DOOM_AT_MENU || h->place == DOOM_AT_GRID) && since(h->f.t, t) >= DOOM_HOLD_MS) p->pick++;
    else if (h->place == DOOM_AT_ASK) {
        p->x = h->f.x;
        p->y = h->f.y;
        p->pick++;
    }
}

void doom_hands_read(doom_hands_t *h, doom_inputs_t *in, int place, int line, int turn, bool news, uint32_t now, doom_pad_t *p)
{
    doom_mark_t m;
    const uint8_t round = __atomic_load_n(&in->round, __ATOMIC_ACQUIRE);
    memset(p, 0, sizeof *p);
    p->x = p->y = -1;
    if (!h->begun || round != h->round) {               /* the game's from here on: what came before is not */
        h->begun = true;
        h->round = round;
        __atomic_store_n(&in->press.got, in->pressAt, __ATOMIC_RELEASE);
        __atomic_store_n(&in->finger.got, in->fingerAt, __ATOMIC_RELEASE);
        for (int i = 0; i < 2; ++i) h->b[i].down = in->was >> i & 1, h->out[i].may = false;
        h->f.on = false;
        spend(h);
        if (h->b[0].down && (place == DOOM_AT_TITLE || place == DOOM_AT_NOWHERE)) {     /* USR1 held as it came up: the way out, from here on */
            h->out[OUT_BUTTON].may = true;
            h->out[OUT_BUTTON].stage = 0;
            h->out[OUT_BUTTON].t = now;
        }
    }
    if (place != h->place && !(in_menu(place) && in_menu(h->place)) && !(in_play(place) && in_play(h->place))) spend(h);
    if (h->place == DOOM_AT_KEYS && place != DOOM_AT_KEYS && (h->f.key || h->f.pans)) h->f.spent = true;     /* (its key is gone) */
    if (in_menu(h->place) && (place == DOOM_AT_NOWHERE || in_play(place)) && !h->out[OUT_FINGER].stage)
        h->out[OUT_FINGER].may = false;                 /* (it picked a game: that is what it was held for) */
    if (h->place == DOOM_AT_NOWHERE && in_play(place)) h->out[0].may = h->out[1].may = false;      /* (held since it loaded: not to go out again) */
    h->place = (uint8_t)place;
    if (line != h->line) {
        h->line = line;
        h->f.t = now;
    }

    const bool pressMore = full(&in->press), fingerMore = full(&in->finger);
    while (take(&in->press, &m))
        for (int i = 0; i < 2; ++i) {
            const bool down = m.y >> i & 1;
            if (down == h->b[i].down) continue;
            if (down) pressed(h, i, m.t, p);
            else released(h, i, m.t, p);
        }
    while (take(&in->finger, &m)) {
        if (m.x < 0) {
            if (h->f.on) lifted(h, m.t, p);
            continue;
        }
        if (!h->f.on) {
            h->f.on = true;
            h->f.spent = place == DOOM_AT_NOWHERE;
            h->f.x0 = h->f.rx = m.x;
            h->f.y0 = h->f.ry = m.y;
            h->f.t = h->f.t0 = h->out[OUT_FINGER].t = m.t;
            h->f.bar = m.y >= (news && !in_menu(place) && place != DOOM_AT_KEYS ? DOOM_BAR_NEAR : DOOM_BAR_Y);
            h->f.key = place == DOOM_AT_KEYS && m.y >= DOOM_KEYS_Y && !h->f.bar;
            h->f.pans = place == DOOM_AT_KEYS && m.y < DOOM_KEYS_Y && line;
            h->f.went = false;
            h->out[OUT_FINGER].may = !h->f.key && !(h->sides && in_play(place));     /* (a key may be held for as long as it takes; a side step too) */
            h->out[OUT_FINGER].stage = 0;
        }
        if (size(m.x - h->f.rx) > DOOM_REST_PX || size(m.y - h->f.ry) > DOOM_REST_PX) {
            h->f.rx = m.x;
            h->f.ry = m.y;
            h->f.t = m.t;
            if (!h->out[OUT_FINGER].stage) h->out[OUT_FINGER].t = m.t;
            if (place == DOOM_AT_SLIDER) h->out[OUT_FINGER].may = false;     /* (it sets one, and may rest there to listen) */
        }
        h->f.x = m.x;
        h->f.y = m.y;
        if (!h->f.spent) moved(h, false, m.t, p);
    }

    /* what is still down, by now */
    if (h->once && since(h->onceT, now) >= DOOM_TWICE_MS) {
        h->once = false;
        p->any++;
    }
    if (h->f.on && !h->f.spent && !h->f.bar && (in_menu(place) || place == DOOM_AT_ASK)) {
        p->x = h->f.x;
        p->y = h->f.y;
        if ((place == DOOM_AT_MENU || place == DOOM_AT_GRID) && !fingerMore && since(h->f.t, now) >= DOOM_HOLD_MS) {  /* (what it opens is not for this touch) */
            h->f.spent = true;
            p->pick++;
        }
    }
    if (h->f.on && !h->f.spent && (h->f.key || h->f.pans)) {
        p->x = h->f.x;
        p->y = h->f.y;
        p->key = h->f.key;
    }
    if (h->sides && in_play(place) && h->f.on && !h->f.spent && !h->f.bar && !h->f.key && !h->f.went && since(h->f.t0, now) >= DOOM_REST_MS)
        p->rest = h->f.x < DOOM_MID_X ? -1 : 1;
    const bool one = h->b[0].down && !h->b[0].spent, two = h->b[1].down && !h->b[1].spent;
    const uint32_t oneMs = one ? since(h->b[0].t, now) : 0, twoMs = two ? since(h->b[1].t, now) : 0;
    if (in_play(place)) {
        p->fire |= two;
        if (h->sides) p->low = one && oneMs >= DOOM_SIDE_MS;  /* (Quake 2: held, a crouch) */
        else p->strafe = one && oneMs >= DOOM_SIDE_MS;
        if (((p->strafe && size(turn) >= DOOM_STEP_HARD) || p->fire) && !h->out[OUT_BUTTON].stage) h->out[OUT_BUTTON].t = now;  /* dodging, shooting: not on its way out yet */
        if (p->fire) h->out[OUT_FINGER].may = false;
    }
    if (h->f.on && !fingerMore) out(h, OUT_FINGER, since(h->out[OUT_FINGER].t, now), p);
    if (h->f.on && h->out[OUT_FINGER].may && h->out[OUT_FINGER].stage == 1) p->going = true;
    if (pressMore) return;                              /* (one of them may be up by now) */
    if (h->b[0].down && !(h->sides && in_play(place))) out(h, OUT_BUTTON, since(h->out[OUT_BUTTON].t, now), p);
    if (h->b[0].down && h->out[OUT_BUTTON].may && h->out[OUT_BUTTON].stage == 1) p->going = true;
    if (!two) return;
    if (!in_menu(place)) p->held = (uint16_t)(twoMs > 60000 ? 60000 : twoMs);
    else if (!h->b[1].held && twoMs >= DOOM_HOLD_MS) {
        h->b[1].held = true;
        h->b[1].goes = place == DOOM_AT_SLIDER;
        h->b[1].next = now + DOOM_AGAIN_MS;
        p->pick++;
    } else if (h->b[1].goes && (int32_t)(now - h->b[1].next) >= 0) {
        h->b[1].next = now + DOOM_AGAIN_MS;
        p->again++;
    }
}

void doom_pad_tilt(doom_pad_t *p, int16_t turn, int16_t walk)
{
    p->walk = walk;
    p->turn = p->strafe ? 0 : turn;
    p->side = p->strafe ? turn : 0;
}

#endif /* RB_DOOM */
