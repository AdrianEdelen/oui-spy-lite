/* doom_meet.c - see doom_meet.h. It keeps nothing in variables of its own: all is in the caller's doom_meet_t.
 *
 * A packet, low byte first. Up to the rules it stays as it is in every version, so that one with another can tell:
 *   0      DOOM_MEET_PACKET
 *   1      DOOM_NET_VERSION
 *   2      what he is (DOOM_MEET_*, 3 bits), his page (1), START (1)
 *   3      his number (4), which time he has the page up (2)
 *   9      his name (DOOM_NAME)
 *   21     his game file's sum (4)
 *          WITH: whom (4 + 2)
 *          HOLDS: what is played (6), how many are in, and each but himself: number (4 + 2) and name; the match (2) */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_meet.h"

#include <string.h>

#define EVERY     250                         /* ms between two packets */
#define HEAD      25
#define FULL_MS   1500                        /* this long not on a full list: there is no place */

typedef struct { const uint8_t *p, *end; bool ok; } rd_t;

static unsigned rd(rd_t *r, int bytes)
{
    unsigned v = 0;
    if (r->end - r->p < bytes) {
        r->ok = false;
        return 0;
    }
    for (int i = 0; i < bytes; ++i) v |= (unsigned)*r->p++ << 8 * i;
    return v;
}

static uint8_t *wr(uint8_t *p, unsigned v, int bytes)
{
    for (int i = 0; i < bytes; ++i) *p++ = (uint8_t)(v >> 8 * i);
    return p;
}

static void rd_name(rd_t *r, char to[DOOM_NAME])
{
    for (int i = 0; i < DOOM_NAME; ++i) to[i] = (char)rd(r, 1);
    to[DOOM_NAME - 1] = 0;
    for (char *c = to; *c; ++c)
        if (*c < ' ' || *c > '~') *c = '?';
}

static doom_who_t rd_who(rd_t *r)
{
    doom_who_t w;
    w.id = rd(r, 4);
    w.run = (uint16_t)rd(r, 2);
    return w;
}

static bool same(doom_who_t a, doom_who_t b) { return a.id == b.id && a.run == b.run; }
static bool within(uint32_t then, uint32_t now, int32_t ms) { return (int32_t)(now - then) < ms; }
static void at_once(doom_meet_t *m) { m->saidAt = m->ms - 10 * EVERY; }

static void looks(doom_meet_t *m)
{
    m->is = DOOM_MEET_LOOKS;
    m->until = m->ms + DOOM_MEET_LOOK;
    m->n = 1;
    m->seat = 0;
    m->who[0] = m->me;
    memcpy(m->names[0], m->name, DOOM_NAME);
    at_once(m);
}

static void holds(doom_meet_t *m)
{
    looks(m);
    m->is = DOOM_MEET_HOLDS;
}

void doom_meet_open(doom_meet_t *m, int kind, uint32_t wad, doom_who_t me, const char *name, const doom_rules_t *rules, uint32_t now)
{
    memset(m, 0, sizeof *m);
    m->kind = (uint8_t)(kind != DOOM_COOP);
    m->wad = wad;
    m->me = me;
    strncpy(m->name, name, DOOM_NAME - 1);
    m->rules = *rules;
    m->ms = now;
    looks(m);
}

void doom_meet_close(doom_meet_t *m)
{
    if (m->is == DOOM_MEET_OFF || m->is == DOOM_MEET_BYE) return;
    m->is = DOOM_MEET_BYE;
    m->calls = m->begins = false;
    m->odd = DOOM_ODD_NONE;
    m->byes = 4;
    at_once(m);
}

static void odd(doom_meet_t *m, int why, const char *name)
{
    m->odd = (uint8_t)why;
    strncpy(m->oddName, name, DOOM_NAME - 1);
    m->oddAt = m->ms;
}

/* What the holder says: to be with him, or it is how he sees it now. */
static void heard_holder(doom_meet_t *m, doom_who_t he, const char name[DOOM_NAME], rd_t *r, bool calls)
{
    doom_rules_t rules;
    doom_who_t who[DOOM_SEATS];
    char names[DOOM_SEATS][DOOM_NAME];
    int seat = -1;
    rules.kind = (uint8_t)rd(r, 1);
    rules.episode = (uint8_t)rd(r, 1);
    rules.map = (uint8_t)rd(r, 1);
    rules.skill = (uint8_t)rd(r, 1);
    rules.monsters = (uint8_t)rd(r, 1);
    rules.minutes = (uint8_t)rd(r, 1);
    const unsigned n = rd(r, 1);
    if (!r->ok || !n || n > DOOM_SEATS) return;
    who[0] = he;
    memcpy(names[0], name, DOOM_NAME);
    for (unsigned i = 1; i < n; ++i) {
        who[i] = rd_who(r);
        rd_name(r, names[i]);
        if (same(who[i], m->me)) seat = (int)i;
    }
    const uint16_t match = (uint16_t)rd(r, 2);
    if (!r->ok) return;

    if (calls && seat < 0) {                  /* it begins without this one */
        odd(m, DOOM_ODD_PLAYS, name);
        if (m->is == DOOM_MEET_WITH && same(m->host, he)) looks(m);
        return;
    }
    if (m->is == DOOM_MEET_HOLDS) {           /* two of them: the lower number has it */
        if (m->calls || he.id > m->me.id) return;
    } else if (m->is == DOOM_MEET_WITH && !same(m->host, he))
        return;
    if (m->is != DOOM_MEET_WITH) {
        m->is = DOOM_MEET_WITH;
        m->host = he;
        m->without = m->ms | 1;
        at_once(m);
    }
    m->rules = rules;
    m->n = (uint8_t)n;
    memcpy(m->who, who, n * sizeof *who);
    memcpy(m->names, names, n * sizeof *names);
    if (seat >= 0) {
        m->seat = (uint8_t)seat;
        m->without = 0;
        if (m->odd == DOOM_ODD_FULL) m->odd = DOOM_ODD_NONE;
    } else {
        m->seat = DOOM_SEATS;
        if (!m->without) m->without = m->ms | 1;
        if (n == DOOM_SEATS && !within(m->without, m->ms, FULL_MS)) odd(m, DOOM_ODD_FULL, "");
    }
    if (calls) {
        m->match = match;
        m->begins = true;
        m->is = DOOM_MEET_OFF;
    }
}

void doom_meet_in(doom_meet_t *m, const uint8_t *p, int len, uint32_t now)
{
    rd_t r = { p, p + (len > 0 ? len : 0), true };
    if (m->is == DOOM_MEET_OFF || m->is == DOOM_MEET_BYE) return;
    m->ms = now;
    const unsigned what = rd(&r, 1);
    if (r.ok && what == DOOM_NET_PACKET && !m->calls) odd(m, DOOM_ODD_PLAYS, "");       /* (a match's moves) */
    if (len < HEAD || what != DOOM_MEET_PACKET) return;
    const unsigned version = rd(&r, 1), bits = rd(&r, 1);
    const doom_who_t he = rd_who(&r);
    char name[DOOM_NAME];
    rd_name(&r, name);
    const uint32_t wad = rd(&r, 4);
    const int is = (int)(bits & 7);
    if (he.id == m->me.id) return;

    int slot = -1;
    for (int i = 0; i < 8; ++i)
        if (m->seen[i].is && m->seen[i].who.id == he.id) slot = i;
    const int why = version != DOOM_NET_VERSION ? DOOM_ODD_BUILD : wad != m->wad ? DOOM_ODD_FILE : (bits >> 3 & 1) != m->kind ? DOOM_ODD_PAGE : DOOM_ODD_NONE;
    if (why || is == DOOM_MEET_BYE) {         /* he is not one of those here, or not any more */
        if (slot >= 0) m->seen[slot].is = DOOM_MEET_OFF;
        if (why && is != DOOM_MEET_BYE) odd(m, why, name);
        else if (m->odd && !strncmp(m->oddName, name, DOOM_NAME)) m->odd = DOOM_ODD_NONE;
        return;
    }
    if (is != DOOM_MEET_LOOKS && is != DOOM_MEET_HOLDS && is != DOOM_MEET_WITH) return;
    if (slot < 0) {                           /* (a place that is free, or the one not heard for the longest) */
        slot = 0;
        for (int i = 1; i < 8 && m->seen[slot].is; ++i)
            if (!m->seen[i].is || (int32_t)(m->seen[i].at - m->seen[slot].at) < 0) slot = i;
    }
    m->seen[slot].who = he;
    m->seen[slot].is = (uint8_t)is;
    m->seen[slot].at = now;
    memcpy(m->seen[slot].name, name, DOOM_NAME);
    if (is == DOOM_MEET_WITH) m->seen[slot].with = rd_who(&r);
    if (!r.ok) m->seen[slot].is = DOOM_MEET_OFF;
    else if (is == DOOM_MEET_HOLDS) heard_holder(m, he, name, &r, bits >> 4 & 1);
}

static int seen(const doom_meet_t *m, doom_who_t he)
{
    for (int i = 0; i < 8; ++i)
        if (m->seen[i].is && same(m->seen[i].who, he)) return i;
    return -1;
}

static bool with_me(const doom_meet_t *m, int i) { return i >= 0 && m->seen[i].is == DOOM_MEET_WITH && same(m->seen[i].with, m->me); }

void doom_meet_tick(doom_meet_t *m, uint32_t now)
{
    if (m->is == DOOM_MEET_OFF) return;
    m->ms = now;
    for (int i = 0; i < 8; ++i)
        if (m->seen[i].is && !within(m->seen[i].at, now, DOOM_MEET_LOST)) m->seen[i].is = DOOM_MEET_OFF;
    if (m->odd && !within(m->oddAt, now, DOOM_MEET_LOST)) m->odd = DOOM_ODD_NONE;

    if (m->is == DOOM_MEET_LOOKS && !within(m->until, now, 0)) holds(m);
    else if (m->is == DOOM_MEET_WITH) {
        const int h = seen(m, m->host);
        if (h >= 0 && m->seen[h].is == DOOM_MEET_HOLDS) return;
        if (h < 0 && m->n > 1 && same(m->who[1], m->me)) holds(m);      /* he is gone, and this one is the next */
        else looks(m);
    } else if (m->is == DOOM_MEET_HOLDS) {
        if (m->calls) {
            if (!within(m->callsAt, now, DOOM_MEET_CALLS)) doom_meet_done(m);
            return;
        }
        int n = 1;
        for (int i = 1; i < m->n; ++i) {      /* who is still there stays in his order, */
            if (!with_me(m, seen(m, m->who[i]))) continue;
            m->who[n] = m->who[i];
            memmove(m->names[n++], m->names[i], DOOM_NAME);
        }
        bool other = n != m->n;
        for (int i = 0; i < 8 && n < DOOM_SEATS; ++i) {       /* ... who is new comes after them */
            bool in = !with_me(m, i);
            for (int k = 1; k < n; ++k) in = in || same(m->who[k], m->seen[i].who);
            if (in) continue;
            m->who[n] = m->seen[i].who;
            memcpy(m->names[n++], m->seen[i].name, DOOM_NAME);
            other = true;
        }
        m->n = (uint8_t)n;
        if (other) at_once(m);
    }
}

int doom_meet_out(doom_meet_t *m, uint8_t *to, uint32_t now)
{
    if (m->is == DOOM_MEET_OFF) return 0;
    const int every = m->is == DOOM_MEET_BYE ? 30 : !m->calls ? EVERY - 15 + (int)((m->me.id ^ m->saidAt) & 31) : within(m->callsAt, now, 1000) ? 60 : 120;
    if (within(m->saidAt, now, every)) return 0;
    if (m->is == DOOM_MEET_BYE && !m->byes--) {
        m->is = DOOM_MEET_OFF;
        return 0;
    }
    m->saidAt = now;
    uint8_t *p = to;
    *p++ = DOOM_MEET_PACKET;
    *p++ = DOOM_NET_VERSION;
    *p++ = (uint8_t)(m->is | m->kind << 3 | m->calls << 4);
    p = wr(p, m->me.id, 4);
    p = wr(p, m->me.run, 2);
    memcpy(p, m->name, DOOM_NAME);
    p = wr(p + DOOM_NAME, m->wad, 4);
    if (m->is == DOOM_MEET_WITH) {
        p = wr(p, m->host.id, 4);
        p = wr(p, m->host.run, 2);
    } else if (m->is == DOOM_MEET_HOLDS) {
        *p++ = m->rules.kind;
        *p++ = m->rules.episode;
        *p++ = m->rules.map;
        *p++ = m->rules.skill;
        *p++ = m->rules.monsters;
        *p++ = m->rules.minutes;
        *p++ = m->n;
        for (int i = 1; i < m->n; ++i) {
            p = wr(p, m->who[i].id, 4);
            p = wr(p, m->who[i].run, 2);
            memcpy(p, m->names[i], DOOM_NAME);
            p += DOOM_NAME;
        }
        p = wr(p, m->match, 2);
    }
    return (int)(p - to);
}

bool doom_meet_set(doom_meet_t *m, const doom_rules_t *rules)
{
    if (m->is == DOOM_MEET_WITH || m->calls) return false;
    m->rules = *rules;
    at_once(m);
    return true;
}

bool doom_meet_start(doom_meet_t *m, uint16_t match, uint32_t now)
{
    if (m->is != DOOM_MEET_HOLDS || m->n < 2 || m->calls) return false;
    m->calls = m->begins = true;
    m->match = match;
    m->ms = m->callsAt = now;
    at_once(m);
    return true;
}

bool doom_meet_begins(doom_meet_t *m)
{
    const bool now = m->begins;
    m->begins = false;
    return now;
}

void doom_meet_done(doom_meet_t *m)
{
    m->is = DOOM_MEET_OFF;
    m->calls = false;
}

#endif
