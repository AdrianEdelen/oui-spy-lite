/* doom_net.c - see doom_net.h. It keeps nothing in variables of its own: all is in the caller's doom_net_t.
 *
 * A packet (DOOM_NET_MOST bytes at most, low byte first), whole in itself, so any of them may be lost or come twice:
 *   0      DOOM_NET_PACKET
 *   1  2   the match's number
 *   3      who sends it (2 bits), his delay (4), his clock stands (1), he has seen two sums that differ (1)
 *   4      each seat as he sees it (2 bits: DOOM_NET_NONE .. OUT)
 *   5      whom he has heard in the last second (4 bits); what follows: his clock, a time sent back, a sum, begin again
 *   6      whose time that is (2), others' words passed on (2), players' moves (4)
 *   7  8   the next tic he runs
 *          for each other seat: how many tics further its moves are here; their way to him at its worst
 *          for each seat that is out: since which tic
 *          the clock's owner: the clock (3, sixteenths of a tic), and one's time with how long it was here (2, 1);
 *          the others: their time (2)
 *          a sum: the tic's number / 32, and the sum (4)
 *          begin again: which time, at which tic (2), which level, the score (4 x 4 x 2)
 *          others' words: who (2) and whom he hears (4), how old they are (8 ms), how he sees the seats, the tic he runs
 *          (2), how much further each seat's moves are there
 *          moves: whose (2 bits) and how many (6), the first one's tic (its low byte, near the tic he runs), and 5
 *          bytes each */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_net.h"

#include <string.h>

#define PASS      6                           /* moves another one lacks before they are passed on to him */
#define RUN_MOST  16                          /* ... of one player's in a packet */
#define HEARD_MS  1000
#define BACK_MS   1500                        /* (more than HEARD_MS: by then another's words of them are there as well) */
#define BYE_MS    1500                        /* who leaves says so for that long at the most */
#define OLD_MS    700                         /* ... and what is older than that is not of now */
/* Long Range at 250 kbit/s takes 32 us a byte, and a frame as long as 104 bytes more than what is in it: 70 % of the air
 * is full at 35 packets a second of each player with players * (bytes + 104) = 625 */
#define AIR_MORE  104
#define AIR_MOST  625
enum { F_CLOCK = 0x10, F_ECHO = 0x20, F_SUM = 0x40, F_AGAIN = 0x80 };

static int64_t at(int32_t tic) { return (int64_t)tic * DOOM_NET_TIC; }
static int32_t tics(int64_t clock) { return (int32_t)(clock >= 0 ? clock / DOOM_NET_TIC : -((DOOM_NET_TIC - 1 - clock) / DOOM_NET_TIC)); }
static bool within(uint32_t then, uint32_t now, int32_t ms) { return (int32_t)(now - then) < ms; }
static int32_t near16(int32_t to, unsigned lo) { return to + (int16_t)(uint16_t)(lo - (uint32_t)to); }
static int32_t near8(int32_t to, unsigned lo) { return to + (int8_t)(uint8_t)(lo - (uint32_t)to); }
static int32_t less(uint32_t a, uint32_t b) { return (int32_t)(a - b); }     /* (of two that go round) */
/* how far a clock is past the time here, in its unit: going round */
static uint32_t past(int64_t clock, uint32_t now) { return (uint32_t)clock - now * 35u; }
static int32_t phase(const doom_net_t *n, int i) { return i * DOOM_NET_TIC / n->seats; }    /* (they do not all speak at once) */

/* He plays, and in the same match: one who has this player out, or is about to, goes his own way. */
static bool same(const doom_net_t *n, int i)
{
    return n->seat[i].is == DOOM_NET_IN && (n->state != DOOM_NET_PLAYS || n->seat[i].says[n->me] < DOOM_NET_ASKED);
}

static bool in(const doom_net_t *n, int i) { return same(n, i) && (i == n->me || within(n->seat[i].linked, n->ms, DOOM_NET_GONE)); }
static bool near(const doom_net_t *n, int i) { return i != n->me && n->seat[i].spoke && within(n->seat[i].heard, n->ms, HEARD_MS); }
static bool both(const doom_net_t *n, int i) { return in(n, i) && near(n, i) && (n->seat[i].hears >> n->me & 1); }   /* ... and the two hear each other */

static unsigned ears(const doom_net_t *n)
{
    unsigned b = 0;
    for (int i = 0; i < DOOM_SEATS; ++i) b |= (unsigned)near(n, i) << i;
    return b;
}

/* To whom there is a way now, over those that play: from one to the next that he hears and that hears him. */
static void links(doom_net_t *n)
{
    unsigned way = 1u << n->me, hears[DOOM_SEATS];
    for (int i = 0; i < DOOM_SEATS; ++i)
        hears[i] = i == n->me ? ears(n) : same(n, i) && within(n->seat[i].saidAt, n->ms, HEARD_MS) ? n->seat[i].hears : 0;
    for (int k = 1; k < DOOM_SEATS; ++k)
        for (int i = 0; i < DOOM_SEATS; ++i)
            for (int j = 0; j < DOOM_SEATS; ++j)
                if ((way >> i & 1) && (hears[i] >> j & 1) && (hears[j] >> i & 1)) way |= 1u << j;
    for (int i = 0; i < DOOM_SEATS; ++i) {
        doom_seat_t *const s = &n->seat[i];
        if (way >> i & 1) s->linked = n->ms;
        /* this one was the one away, and hears the first of them again: the rest have a moment to be heard, too */
        else if (!n->with && way != 1u << n->me && s->spoke && !within(s->linked, n->ms, DOOM_NET_GONE - BACK_MS)) s->linked = n->ms - (DOOM_NET_GONE - BACK_MS);
    }
    n->with = (uint8_t)(way & ~(1u << n->me));
}

static int first(const doom_net_t *n)         /* the lowest that plays and is there: his is the clock, and the word */
{
    for (int i = 0; i < DOOM_SEATS; ++i)
        if (in(n, i)) return i;
    return n->me;
}

int doom_net_players(const doom_net_t *n)
{
    int k = 0;
    for (int i = 0; i < DOOM_SEATS; ++i) k += n->seat[i].is == DOOM_NET_IN || n->seat[i].is == DOOM_NET_ASKED;
    return k;
}

void doom_net_begin(doom_net_t *n, uint16_t match, int me, int seats, int delay, uint32_t now)
{
    memset(n, 0, sizeof *n);
    n->state = DOOM_NET_PLAYS;
    n->me = (uint8_t)me;
    n->seats = (uint8_t)seats;
    n->match = match;
    n->ms = n->began = n->linksAt = n->bucketAt = n->lookFrom = n->wayFrom = n->slowAt = n->quickAt = now;
    n->delay = (uint8_t)delay;
    n->way[0] = n->way[1] = 0xffff;
    n->deaf = now + DOOM_NET_LOAD;
    n->sent = now - 1000;
    for (int i = 0; i < seats; ++i) {
        n->seat[i].is = DOOM_NET_IN;
        n->seat[i].delay = (uint8_t)delay;
        n->seat[i].heard = n->seat[i].saidAt = now - 2 * HEARD_MS;
        n->seat[i].linked = now + DOOM_NET_LOAD - DOOM_NET_GONE;
        memset(n->seat[i].says, DOOM_NET_IN, sizeof n->seat[i].says);
    }
}

/* ------------------------------------------------------------------ time */

/* There is no way to one for long, or one left: at which tic he is out, the same for all (doom_net.h). Who has no way
 * to anybody is the one away himself: he waits longer. One who has this player out: first it is seen whose match it is
 * (doom_net_in). */
static void settle(doom_net_t *n)
{
    int others = 0;
    for (int i = 0; i < DOOM_SEATS; ++i) {
        doom_seat_t *const s = &n->seat[i];
        others += in(n, i) && (n->with >> i & 1);
        if (s->is == DOOM_NET_IN && !same(n, i) && !s->over) s->over = n->ms | 1;
        if (s->is == DOOM_NET_OUT && !s->outAt) s->outAt = n->ms | 1;
    }
    if (first(n) != n->me) return;
    for (int i = 0; i < DOOM_SEATS; ++i) {
        doom_seat_t *const s = &n->seat[i];
        if (i != n->me && s->is == DOOM_NET_IN && !in(n, i) && (!same(n, i) ? !within(s->over, n->ms, HEARD_MS + 300) : others || !within(s->linked, n->ms, DOOM_NET_ALONE))) s->is = DOOM_NET_ASKED;
    }
    /* All that are out of reach go together, and not before everyone who is there has each of them out, or is about to:
     * until then one of them may play on with one who is there, and the two run more of a third one's moves than is known
     * here. */
    for (int i = 0; i < DOOM_SEATS; ++i) {
        if (i == n->me || n->seat[i].is == DOOM_NET_NONE || in(n, i)) continue;
        if (n->seat[i].is == DOOM_NET_IN) return;
        for (int j = 0; j < DOOM_SEATS; ++j)
            if (j != n->me && j != i && in(n, j) && n->seat[j].says[i] < DOOM_NET_ASKED) return;
    }
    for (int i = 0; i < DOOM_SEATS; ++i) {
        doom_seat_t *const s = &n->seat[i];
        if (i == n->me || s->is < DOOM_NET_ASKED) continue;
        int32_t most = s->got;                /* as far as anyone has his moves */
        bool now = true;                      /* they all have him out, and have said so just now */
        for (int j = 0; j < DOOM_SEATS; ++j) {
            const doom_seat_t *const o = &n->seat[j];
            if (j == n->me || j == i || !in(n, j)) continue;
            if (o->has[i] > most) most = o->has[i];
            now = now && o->says[i] == DOOM_NET_OUT && within(o->saidAt, n->ms, OLD_MS);
        }
        if (s->is == DOOM_NET_ASKED) {
            s->is = DOOM_NET_OUT;
            s->out = most;
        } else if (now && most < s->out && n->run <= s->out && s->outAt && !within(s->outAt, n->ms, BYE_MS + OLD_MS + 100))
            s->out = most;                    /* he left, and who had his last moves did too: nobody can have run them, or get them now */
    }
}

/* How far ahead the moves are made: as long as they take to get to the others, less what does not show. One more at
 * once, one less when it was enough for a while. */
static void slower(doom_net_t *n)
{
    int worst = 0;
    for (int i = 0; i < DOOM_SEATS; ++i)
        if (i != n->me && in(n, i) && n->seat[i].needs > worst) worst = n->seat[i].needs;
    int want = (worst - DOOM_NET_SLACK + 7) / 8;
    want = want < 1 ? 1 : want > DOOM_NET_SLOW ? DOOM_NET_SLOW : want;
    if (want >= n->delay) n->quickAt = n->ms;
    if (want > n->delay && !within(n->slowAt, n->ms, 200)) {
        n->delay++;
        n->slowAt = n->ms;
    } else if (want < n->delay && !within(n->quickAt, n->ms, 2500)) {
        n->delay--;
        n->quickAt = n->ms;
    }
}

static void limit(doom_net_t *n)              /* the clock waits for a tic that cannot be run, not for ever so long behind it */
{
    const int64_t end = at(n->run + DOOM_NET_LAG);
    n->held = n->clock > end;
    if (n->held) n->clock = end;
}

static int lacks(const doom_net_t *n)         /* the seat whose move for the next tic is not here; -1 */
{
    for (int i = 0; i < DOOM_SEATS; ++i) {
        const doom_seat_t *s = &n->seat[i];
        if (s->is != DOOM_NET_NONE && s->got <= n->run && !(s->is == DOOM_NET_OUT && n->run >= s->out)) return i;
    }
    return -1;
}

void doom_net_tick(doom_net_t *n, uint32_t now)
{
    const int32_t d = (int32_t)(now - n->ms);
    if (n->state == DOOM_NET_OFF) return;
    if (d > 0) {
        const int32_t most = d * 5 / 4, by = n->ahead > most ? most : n->ahead < -most ? -most : n->ahead;
        n->ms = now;
        n->ahead -= by;
        n->clock += d * 35 + by;
        limit(n);
    }
    if (!within(n->linksAt, now, 40)) {
        links(n);
        n->linksAt = now;
    }
    if (n->state != DOOM_NET_PLAYS) return;

    settle(n);
    const int owner = first(n);
    if (owner != n->owner) {
        n->owner = (uint8_t)owner;
        n->seen = false;
        n->ahead = 0;
        n->way[0] = n->way[1] = 0xffff;
    }
    if (!within(n->lookFrom, now, 500)) {     /* where the owner's clock is, from the quickest of its packets */
        if (n->seen && owner != n->me) {
            const int32_t off = less(n->best, past(n->clock, now));
            n->ahead = 0;
            if (off > 4 * DOOM_NET_TIC || off < -4 * DOOM_NET_TIC) n->clock += off, limit(n);
            else if (off > 120 || off < -120) n->ahead = off;
        }
        n->seen = false;
        n->lookFrom = now;
    }
    if (!within(n->wayFrom, now, 2000)) {
        n->way[1] = n->way[0];
        n->way[0] = 0xffff;
        n->wayFrom = now;
    }
    if (!within(n->bucketAt, now, 500)) {
        for (int i = 0; i < DOOM_SEATS; ++i) {
            memmove(n->seat[i].worst + 1, n->seat[i].worst, sizeof n->seat[i].worst - 1);
            n->seat[i].worst[0] = 0;
        }
        n->bucketAt = now;
    }
    if (within(n->deaf, now, 0)) n->quickAt = n->slowAt = now;
    else slower(n);
    if (!n->stuck && n->clock >= at(n->run) && lacks(n) >= 0) n->stuck = now | 1;
}

/* ------------------------------------------------------------------ the game's side */

bool doom_net_makes(const doom_net_t *n)
{
    return n->state == DOOM_NET_PLAYS && n->seat[n->me].got < tics(n->clock + phase(n, n->me)) + n->delay + 1;
}

void doom_net_make(doom_net_t *n, const doom_move_t *mv)
{
    doom_seat_t *const s = &n->seat[n->me];
    s->mv[s->got++ % DOOM_NET_RING] = *mv;
}

bool doom_net_next(doom_net_t *n, doom_turn_t *t)
{
    memset(t, 0, sizeof *t);
    if (n->state != DOOM_NET_PLAYS || n->clock < at(n->run) || lacks(n) >= 0) return false;
    for (int i = 0; i < DOOM_SEATS; ++i) {
        const doom_seat_t *s = &n->seat[i];
        if (s->is == DOOM_NET_NONE) continue;
        if (s->is == DOOM_NET_OUT && n->run >= s->out) {
            if (!s->gone) t->goes |= (uint8_t)(1 << i);
            continue;
        }
        t->mv[i] = s->mv[n->run % DOOM_NET_RING];
        t->plays |= (uint8_t)(1 << i);
    }
    n->going = t->goes;
    t->again = n->againDue && n->run >= n->againTic;
    t->level = n->againLevel;
    return true;
}

/* ms the next tic is due already and cannot be run (the stamp is never 0, so it may be one ahead) */
static uint32_t stood(const doom_net_t *n, uint32_t now)
{
    const int32_t d = less(now, n->stuck);
    return d > 0 ? (uint32_t)d : 0;
}

void doom_net_ran(doom_net_t *n, uint32_t now)
{
    for (int i = 0; i < DOOM_SEATS; ++i)      /* (as the game was told: an earlier tic may have come in meanwhile) */
        if (n->going >> i & 1) n->seat[i].gone = true;
    if (n->againDue && n->run >= n->againTic) n->againDue = n->differs = false;
    n->run++;
    if (!n->stuck) return;
    const uint32_t d = stood(n, now);
    n->stuck = 0;
    n->stalls++;
    n->stallSum += d;
    if (d > n->stallMost) n->stallMost = d;
}

void doom_net_hold(doom_net_t *n, uint32_t ms, uint32_t now)
{
    n->ms = now;
    n->clock = at(n->run) - (int32_t)ms * 35;
    n->ahead = 0;
    n->seen = false;
    n->lookFrom = now;
    n->loaded = n->run;
    n->stuck = 0;
    n->deaf = now + ms + 300;
    for (int i = 0; i < DOOM_SEATS; ++i) {
        memset(n->seat[i].worst, 0, sizeof n->seat[i].worst);
        n->seat[i].needs = 0;
    }
}

/* Two games are not the same any more: the clock's owner has all of them begin the level again, at the first tic his own
 * move is not made for; the others tell him. */
static void drift(doom_net_t *n)
{
    if (!n->differs) n->drifts++;
    n->differs = true;
    if (first(n) != n->me || n->againDue || !n->checks) return;      /* (before its own first sum it knows neither level nor score) */
    if (!++n->againNo) n->againNo = 1;
    n->againDue = true;
    n->againTic = n->seat[n->me].got;
    n->againLevel = n->level;
    memcpy(n->againScore, n->score, sizeof n->score);
}

static void compare(doom_net_t *n, doom_seat_t *s)
{
    if (!s->checked) return;
    const int32_t tic = near8(n->run >> 5, s->checkNo) * 32;
    if (tic > n->run) return;                 /* (not run here yet) */
    s->checked = false;
    if (n->againNo && tic <= n->againTic) return;
    for (int k = 0; k < 8; ++k)
        if (n->checkTic[k] == tic && tic && n->check[k] != s->check) {
            drift(n);
            return;
        }
}

bool doom_net_sums(const doom_net_t *n) { return n->run && !(n->run & 31); }

void doom_net_sum(doom_net_t *n, uint32_t sum, int level, const int16_t score[DOOM_SEATS][DOOM_SEATS])
{
    const int k = n->checks++ & 7;
    n->checkTic[k] = n->run;
    n->check[k] = sum;
    n->level = (uint8_t)level;
    memcpy(n->score, score, sizeof n->score);
    for (int i = 0; i < DOOM_SEATS; ++i)
        if (n->seat[i].is == DOOM_NET_IN) compare(n, &n->seat[i]);
}

int doom_net_waits(const doom_net_t *n, uint32_t *ms, uint32_t now)
{
    if (n->state != DOOM_NET_PLAYS || !n->stuck) return -1;
    *ms = stood(n, now);
    return lacks(n);
}

static void leave(doom_net_t *n, int as, uint32_t now)
{
    n->state = (uint8_t)as;
    n->seat[n->me].is = DOOM_NET_OUT;
    n->seat[n->me].out = n->seat[n->me].got;
    n->byeAt = now;
}

void doom_net_bye(doom_net_t *n, uint32_t now)
{
    if (n->state == DOOM_NET_PLAYS) leave(n, DOOM_NET_LEFT, now);
}

bool doom_net_over(const doom_net_t *n, uint32_t now)
{
    if ((n->state != DOOM_NET_LEFT && n->state != DOOM_NET_LOST) || !within(n->byeAt, now, BYE_MS)) return true;
    for (int j = 0; j < DOOM_SEATS; ++j) {
        const doom_seat_t *const o = &n->seat[j];
        if (j != n->me && both(n, j) && (o->says[n->me] != DOOM_NET_OUT || o->has[n->me] < n->seat[n->me].out)) return false;
    }
    return !within(n->byeAt, now, 250);
}

/* ------------------------------------------------------------------ a packet comes */

typedef struct { const uint8_t *p, *end; bool bad; } reader_t;
static unsigned r8(reader_t *r)
{
    if (r->p < r->end) return *r->p++;
    r->bad = true;
    return 0;
}
static unsigned r16(reader_t *r) { const unsigned a = r8(r); return a | r8(r) << 8; }

/* What seat j says it has, how it sees the seats and whom it hears: by itself, or through others a while ago. */
static void said(doom_net_t *n, int j, int32_t run, const int32_t has[DOOM_SEATS], unsigned is, unsigned hears, uint32_t ago)
{
    doom_seat_t *const o = &n->seat[j];
    if ((int32_t)(n->ms - ago - o->saidAt) >= 0) {
        o->saidAt = n->ms - ago;
        o->hears = (uint8_t)hears;
    }
    if (run > o->run) o->run = run;           /* (these only ever grow: old words do no harm) */
    for (int i = 0; i < DOOM_SEATS; ++i) {
        const uint8_t st = is >> 2 * i & 3;
        if (has[i] > o->has[i]) o->has[i] = has[i];
        if (st > o->says[i]) o->says[i] = st;
    }
}

static void moves(doom_net_t *n, int i, int32_t tic, int count, const uint8_t *p)
{
    doom_seat_t *const s = &n->seat[i];
    if (i == n->me || s->is == DOOM_NET_NONE || s->is == DOOM_NET_ASKED) return;       /* (asked: as it stands now is what was said) */
    for (; count-- > 0; ++tic, p += 5) {
        if (tic != s->got) continue;          /* (here already) */
        if ((s->is == DOOM_NET_OUT && tic >= s->out) || tic >= n->run + DOOM_NET_RING) return;
        s->mv[tic % DOOM_NET_RING] = (doom_move_t){ (int8_t)p[0], (int8_t)p[1], (int16_t)(p[2] | p[3] << 8), p[4] };
        s->got++;
        if (within(n->deaf, n->ms, 0)) continue;
        const int32_t way = (int32_t)(n->clock - at(tic - s->delay)) + phase(n, i);     /* since it was made */
        const int eighths = way <= 0 ? 0 : way > 31 * DOOM_NET_TIC ? 255 : (int)(way * 8 / DOOM_NET_TIC);
        if (eighths > s->worst[0]) s->worst[0] = (uint8_t)eighths;
        if (n->clock > at(tic + 1)) n->lates++;
    }
}

void doom_net_in(doom_net_t *n, const uint8_t *p, int len, uint32_t now)
{
    reader_t r = { p, p + len, false };
    if (n->state == DOOM_NET_OFF) return;
    if (len < 9 || r8(&r) != DOOM_NET_PACKET || r16(&r) != n->match) return;
    const unsigned who = r8(&r), is = r8(&r), what = r8(&r), many = r8(&r);
    const int j = who & 3, me = n->me;
    doom_seat_t *const o = &n->seat[j];
    if (j == me || o->is == DOOM_NET_NONE) return;

    /* all of it is read first: one that is cut off changes nothing */
    const int32_t run = near16(n->run, r16(&r));
    int32_t has[DOOM_SEATS] = { 0 }, out[DOOM_SEATS] = { 0 };
    unsigned needs = 0, clock = 0, stamp = 0, held = 0, no = 0, againNo = 0, againTic = 0, level = 0;
    uint32_t sum = 0;
    int16_t score[DOOM_SEATS][DOOM_SEATS];
    struct { uint8_t who, hears, ago, is; int32_t run, has[DOOM_SEATS]; } w[3];
    struct { uint8_t who, count, tic; const uint8_t *p; } mv[15];
    for (int i = 0; i < DOOM_SEATS; ++i) {
        if (i == j || !(is >> 2 * i & 3)) continue;
        has[i] = run + (int32_t)r8(&r);
        const unsigned way = r8(&r);
        if (i == me) needs = way;
    }
    for (int i = 0; i < DOOM_SEATS; ++i)
        if ((is >> 2 * i & 3) == DOOM_NET_OUT) out[i] = near16(n->run, r16(&r));
    if (what & F_CLOCK) {
        clock = r16(&r);
        clock |= r8(&r) << 16;
        if (what & F_ECHO) stamp = r16(&r), held = r8(&r);
    } else stamp = r16(&r);
    if (what & F_SUM) {
        no = r8(&r);
        sum = r16(&r);
        sum |= (uint32_t)r16(&r) << 16;
    }
    if (what & F_AGAIN) {
        againNo = r8(&r);
        againTic = r16(&r);
        level = r8(&r);
        for (int i = 0; i < DOOM_SEATS * DOOM_SEATS; ++i) score[i / DOOM_SEATS][i % DOOM_SEATS] = (int16_t)r16(&r);
    }
    const int words = many >> 2 & 3, runs = many >> 4;
    for (int k = 0; k < words; ++k) {
        memset(&w[k], 0, sizeof w[k]);
        const unsigned b = r8(&r);
        w[k].who = b & 3;
        w[k].hears = b >> 4;
        w[k].ago = (uint8_t)r8(&r);
        w[k].is = (uint8_t)r8(&r);
        w[k].run = near16(n->run, r16(&r));
        for (int i = 0; i < DOOM_SEATS; ++i)
            if (w[k].is >> 2 * i & 3) w[k].has[i] = w[k].run + (int32_t)r8(&r);
    }
    for (int k = 0; k < runs; ++k) {
        const unsigned b = r8(&r);
        mv[k].who = b & 3;
        mv[k].count = (uint8_t)(b >> 2);
        mv[k].tic = (uint8_t)r8(&r);
        mv[k].p = r.p;
        if (mv[k].count * 5 > r.end - r.p) r.bad = true;
        else r.p += mv[k].count * 5;
    }
    if (r.bad || (is >> 2 * me & 3) == DOOM_NET_NONE) return;
    bool alike = false;

    doom_net_tick(n, now);
    n->in++;
    o->heard = now;
    o->spoke = true;
    said(n, j, run, has, is, what & 15, 0);
    if (n->state == DOOM_NET_PLAYS && (is >> 2 * me & 3) == DOOM_NET_OUT && (is >> 2 * j & 3) != DOOM_NET_OUT) {
        /* he has this one out, and plays: which of the two is the match? A second later, when all have said who is with
         * them; and whoever has him out is not. Who is with this one counts also while he is not heard for a moment: if
         * both went, nobody would be left. Who is still with the loser is told that he goes. */
        int his = 1, ours = 1, hisLow = j, ourLow = me;
        for (int i = DOOM_SEATS; i-- > 0;) {
            if (i == j || i == me) continue;
            if ((is >> 2 * i & 3) == DOOM_NET_IN && (what >> i & 1) && n->seat[i].says[j] != DOOM_NET_OUT) his++, hisLow = i < hisLow ? i : hisLow;
            if (in(n, i) || (same(n, i) && near(n, i))) ours++, ourLow = i < ourLow ? i : ourLow;
        }
        if (!o->over) o->over = now | 1;
        else if (!within(o->over, now, HEARD_MS) && (his > ours || (his == ours && hisLow < ourLow))) {
            leave(n, DOOM_NET_LOST, now);
            return;
        }
    }
    if ((is >> 2 * j & 3) == DOOM_NET_OUT) {  /* he leaves */
        /* (one who is being taken out goes when the clock's owner says, not when he does: it may be settled already) */
        if (!o->gone && (o->is == DOOM_NET_IN || (o->is == DOOM_NET_OUT && out[j] < o->out))) o->is = DOOM_NET_OUT, o->out = out[j];
    } else if (o->is == DOOM_NET_IN) {        /* (one who is out has no say: only his last moves count) */
        o->delay = who >> 2 & 15;
        o->needs = (uint8_t)needs;
        for (int i = 0; i < DOOM_SEATS; ++i) {
            doom_seat_t *const s = &n->seat[i];
            const unsigned st = is >> 2 * i & 3;
            if (i == j || i == me) continue;
            if (s->is == DOOM_NET_NONE || s->gone || !(what >> me & 1)) continue;     /* (whoever does not hear this one may be deaf) */
            if (st == DOOM_NET_ASKED && s->is == DOOM_NET_IN) s->is = DOOM_NET_ASKED;
            else if (st == DOOM_NET_OUT && (s->is != DOOM_NET_OUT || out[i] < s->out)) {
                s->is = DOOM_NET_OUT;
                s->out = out[i];
            }
        }
        for (int k = 0; k < words; ++k)
            if (w[k].who != me && w[k].who != j && n->seat[w[k].who].is != DOOM_NET_NONE)
                said(n, w[k].who, w[k].run, w[k].has, w[k].is, w[k].hears, w[k].ago * 8u);
        /* his sum, and that he has seen another one: where the two hear each other, or each would have the level begun
         * again by itself, and where the same play in both games, for only then are their sums the same */
        alike = in(n, j);
        for (int i = 0; i < DOOM_SEATS; ++i) alike = alike && ((is >> 2 * i & 3) == DOOM_NET_OUT) == (n->seat[i].is == DOOM_NET_OUT);
        if ((who & 0x80) && alike && (!n->againNo || run > n->againTic)) drift(n);
    }

    for (int k = 0; k < runs; ++k)
        if (mv[k].who == j || o->is == DOOM_NET_IN) moves(n, mv[k].who, near8(run, mv[k].tic), mv[k].count, mv[k].p);
    if (!same(n, j)) return;                  /* (he went his own way: his clock and his word are not for this one) */

    if (what & F_CLOCK) {
        if (j == n->owner && run >= n->loaded && !(who & 0x40)) {
            const unsigned way = n->way[0] < n->way[1] ? n->way[0] : n->way[1];
            const int64_t mark = n->clock / 125 * 2, to = mark + ((int32_t)((clock - (uint32_t)mark) << 8) >> 8);      /* (24 bits of it came) */
            const uint32_t look = past(to * 125 / 2 + (int32_t)(way == 0xffff ? 20 : way / 2) * 35, now);
            if (!n->seen || less(look, n->best) > 0) n->best = look;
            n->seen = true;
        }
        if ((what & F_ECHO) && (int)(many & 3) == me) {
            const uint16_t d = (uint16_t)(now - stamp - held);
            if (d < 1000 && d < n->way[0]) n->way[0] = d;
        }
    } else {
        o->stamp = (uint16_t)stamp;
        o->stampAt = now;
        o->stamped = true;
    }
    if ((what & F_AGAIN) && (!n->againNo || (int8_t)(againNo - n->againNo) > 0)) {
        const int32_t at = near16(n->run, againTic);
        n->againNo = (uint8_t)againNo;
        n->againTic = at;
        n->againLevel = (uint8_t)level;
        n->againDue = at >= n->run;
        memcpy(n->againScore, score, sizeof score);
    }
    if ((what & F_SUM) && alike) {
        o->checkNo = (uint8_t)no;
        o->check = sum;
        o->checked = true;
        compare(n, o);
    }
}

/* ------------------------------------------------------------------ a packet goes */

static uint8_t *w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); return p + 2; }

static uint8_t *run_of(const doom_net_t *n, uint8_t *p, int i, int32_t from, int count)
{
    *p++ = (uint8_t)(i | count << 2);
    *p++ = (uint8_t)from;
    for (; count--; ++from) {
        const doom_move_t m = n->seat[i].mv[from % DOOM_NET_RING];
        *p++ = (uint8_t)m.ahead;
        *p++ = (uint8_t)m.side;
        p = w16(p, (uint16_t)m.turn);
        *p++ = m.buttons;
    }
    return p;
}

static uint8_t further(int32_t got, int32_t run) { return got <= run ? 0 : got - run > 255 ? 255 : (uint8_t)(got - run); }

int doom_net_out(doom_net_t *n, uint8_t *to, uint32_t now)
{
    const int me = n->me, players = doom_net_players(n);
    const doom_seat_t *const mine = &n->seat[me];
    if (n->state == DOOM_NET_OFF) return 0;
    /* a tic a packet, or two where that would fill the air (AIR_MOST); without a new move now and then all the same */
    const int each = (n->size / 16 + AIR_MORE) * players > AIR_MOST ? 2 : 1, since = (int)(now - n->sent);
    if (players < 2 && n->state == DOOM_NET_PLAYS) {
        if (since < 250) return 0;
    } else if (since < (each > 1 ? 70 : 40) && (mine->got - n->told < each || since < 12)) return 0;

    const bool owner = first(n) == me && n->state == DOOM_NET_PLAYS;
    unsigned is = 0, what = ears(n) | (owner ? F_CLOCK : 0);
    for (int i = 0; i < DOOM_SEATS; ++i) is |= (unsigned)n->seat[i].is << 2 * i;
    int back = -1;                            /* whose time goes back */
    for (int k = 1; owner && k <= DOOM_SEATS && back < 0; ++k) {
        const int i = (n->echo + k) % DOOM_SEATS;
        if (i != me && n->seat[i].stamped && within(n->seat[i].stampAt, now, 250)) back = i;
    }
    if (back >= 0) {
        n->echo = (uint8_t)back;
        n->seat[back].stamped = false;
        what |= F_ECHO;
    }
    const int sumAt = (n->checks - 1) & 7;
    if (n->checks && n->run - n->checkTic[sumAt] < 12) what |= F_SUM;
    if (n->againNo && n->run < n->againTic + DOOM_NET_RING) what |= F_AGAIN;

    uint8_t *p = to;
    *p++ = DOOM_NET_PACKET;
    p = w16(p, n->match);
    *p++ = (uint8_t)(me | n->delay << 2 | n->held << 6 | n->differs << 7);
    *p++ = (uint8_t)is;
    *p++ = (uint8_t)what;
    uint8_t *const many = p++;
    *many = back >= 0 ? (uint8_t)back : 0;
    p = w16(p, (uint16_t)n->run);
    for (int i = 0; i < DOOM_SEATS; ++i) {
        const doom_seat_t *const s = &n->seat[i];
        if (i == me || s->is == DOOM_NET_NONE) continue;
        uint8_t most = 0;
        for (int k = 0; k < 4; ++k) most = s->worst[k] > most ? s->worst[k] : most;
        *p++ = further(s->got, n->run);
        *p++ = most;
    }
    for (int i = 0; i < DOOM_SEATS; ++i)
        if (n->seat[i].is == DOOM_NET_OUT) p = w16(p, (uint16_t)n->seat[i].out);
    if (owner) {
        const uint32_t c = (uint32_t)(n->clock / 125 * 2);
        p = w16(p, c & 0xffff);
        *p++ = (uint8_t)(c >> 16);
        if (back >= 0) {
            p = w16(p, n->seat[back].stamp);
            *p++ = (uint8_t)(now - n->seat[back].stampAt);
        }
    } else p = w16(p, now & 0xffff);
    if (what & F_SUM) {
        *p++ = (uint8_t)(n->checkTic[sumAt] >> 5);
        p = w16(p, n->check[sumAt] & 0xffff);
        p = w16(p, n->check[sumAt] >> 16);
    }
    if (what & F_AGAIN) {
        *p++ = n->againNo;
        p = w16(p, (uint16_t)n->againTic);
        *p++ = n->againLevel;
        for (int i = 0; i < DOOM_SEATS * DOOM_SEATS; ++i) p = w16(p, (uint16_t)n->againScore[i / DOOM_SEATS][i % DOOM_SEATS]);
    }

    /* others' words, for who does not hear them himself */
    int words = 0, runs = 0;
    for (int k = 0; k < DOOM_SEATS; ++k) {
        const doom_seat_t *const s = &n->seat[k];
        const uint32_t ago = now - s->saidAt;
        bool deaf = false;
        if (k == me || s->is != DOOM_NET_IN || ago >= HEARD_MS) continue;
        for (int j = 0; j < DOOM_SEATS; ++j) deaf |= j != k && both(n, j) && !(n->seat[j].hears >> k & 1);
        if (!deaf) continue;
        *p++ = (uint8_t)(k | s->hears << 4);
        *p++ = (uint8_t)((ago + 7) / 8);
        uint8_t *const sees = p++;
        *sees = 0;
        p = w16(p, (uint16_t)s->run);
        for (int i = 0; i < DOOM_SEATS; ++i) {
            if (n->seat[i].is == DOOM_NET_NONE) continue;
            *sees |= (uint8_t)(s->says[i] << 2 * i);
            *p++ = further(s->has[i], s->run);
        }
        ++words;
    }

    /* my moves that not everyone who hears me has, the oldest first; the others get them from those */
    int32_t from = mine->got, all = from;
    bool some = false;
    for (int j = 0; j < DOOM_SEATS; ++j) {
        const int32_t has = n->seat[j].has[me];
        if (j == me || !in(n, j)) continue;
        if (has < all) all = has;
        if (both(n, j)) some = true, from = has < from ? has : from;
    }
    if (!some) from = n->sentN & 1 && all < mine->got - RUN_MOST ? mine->got - RUN_MOST : all;    /* (one may hear it all the same) */
    if (from < mine->got - DOOM_NET_RING) from = mine->got - DOOM_NET_RING;
    if (from < 0) from = 0;
    int count = mine->got - from > RUN_MOST ? RUN_MOST : (int)(mine->got - from);
    const int room = (int)(to + DOOM_NET_MOST - p - 2) / 5;
    if (count > room) count = room;
    if (count > 0) p = run_of(n, p, me, from, count), ++runs;

    /* what another lacks of a third one's: passed on, another one's first in each packet */
    for (int q = 0; q < DOOM_SEATS; ++q) {
        const int i = (int)(n->sentN + (uint32_t)q) % DOOM_SEATS;
        const doom_seat_t *const s = &n->seat[i];
        if (i == me || s->is == DOOM_NET_NONE || s->is == DOOM_NET_ASKED || n->state != DOOM_NET_PLAYS) continue;
        int32_t lack = s->got;
        bool deaf = s->is == DOOM_NET_OUT;    /* (he does not say it himself again) */
        for (int j = 0; j < DOOM_SEATS; ++j) {
            const doom_seat_t *const o = &n->seat[j];
            if (j == i || !both(n, j) || o->has[i] >= s->got) continue;
            if (o->has[i] < lack) lack = o->has[i];
            deaf |= !(o->hears >> i & 1);
        }
        int32_t k = s->got - lack;
        if (k < (deaf ? 1 : PASS)) continue;
        if (lack < s->got - DOOM_NET_RING) continue;          /* (gone from here too) */
        if (k > RUN_MOST) k = RUN_MOST;
        const int left = (int)(to + DOOM_NET_MOST - p - 2) / 5;
        if (k > left) k = left;
        if (k <= 0) break;
        p = run_of(n, p, i, lack, (int)k);
        ++runs;
        n->passed += (uint32_t)k;
    }
    *many |= (uint8_t)(words << 2 | runs << 4);
    n->sent = now;
    n->told = mine->got;
    n->sentN++;
    n->sentBytes += (uint32_t)(p - to);
    n->size += (p - to) - n->size / 16;
    return (int)(p - to);
}

#endif /* RB_DOOM */
